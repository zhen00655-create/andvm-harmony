// SPDX-License-Identifier: GPL-2.0-or-later
// ARM64 kernel ABI based on the pinned Kernarium darwin/runtime/static_guest.cpp.
#include "cpu/arm64/engine_adapters.hpp"
#include "cpu/arm64/floating_controls.hpp"
#include "cpu/arm64/fp_environment.hpp"
#include "cpu/arm64/id_registers.hpp"
#include "cpu/engine.hpp"
#include "memory/static_guest_memory.hpp"
#include "runtime/aarch32_guest.hpp"
#include <algorithm>
#include <cstring>
#include <asm/hwcap.h>
#include <sys/auxv.h>

namespace {
using namespace uml::cpu;
namespace a32 = uml::runtime::aarch32;

const HostCapabilities &capabilities() {
    static const auto caps = [] {
        auto host = baseline_host_capabilities();
        const auto bits = getauxval(AT_HWCAP);
        auto has = [&](ArmFeature feature, unsigned long bit) {
            const bool present = bits & bit;
            host.supported.set(static_cast<std::size_t>(feature), present);
            return present;
        };
        host.sha2 = has(ArmFeature::sha256, HWCAP_SHA2);
        host.sha512 = has(ArmFeature::sha512, HWCAP_SHA512);
        host.fp16 = has(ArmFeature::fp16, HWCAP_ASIMDHP);
        return host;
    }();
    return caps;
}

bool signal_return(arm64::CpuState &cpu, void *) noexcept {
    if (cpu.pc != DARWIN_UML_SIGRETURN_TRAMPOLINE) return false;
    cpu.registers[8] = DARWIN_UML_NR_RT_SIGRETURN;
    cpu.pc += 4;
    return true;
}

struct Execution {
    arm64::CpuState cpu{};
    uml::memory::StaticGuestMemory memory;
    std::unique_ptr<CpuEngine> engine = arm64::detail::make_gadget_engine({capabilities()});
};

int enter(darwin_uml_guest_registers &r, darwin_uml_guest_fp_registers &fp,
          unsigned long generation, unsigned long &tls) {
    HostCapabilitiesScope scope{capabilities()};
    static thread_local Execution state;
    auto &cpu = state.cpu;
    state.memory.set_generation(generation);
    const bool compat = r.pstate & 0x10;
    const auto mask = arm64::fpcr_writable_mask_for(capabilities());
    if (compat) {
        if (!a32::entry_is_valid(r)) return DARWIN_UML_EVENT_FATAL;
        a32::load_a32_cpu(cpu, r, fp, tls, mask);
    } else {
        if (r.pc == DARWIN_UML_SIGRETURN_TRAMPOLINE) {
            r.x[8] = DARWIN_UML_NR_RT_SIGRETURN;
            r.pc += 4;
            return DARWIN_UML_EVENT_SYSCALL;
        }
        cpu.tbi_enabled = true;
        std::copy_n(r.x, 29, cpu.registers.begin());
        cpu.registers[29] = r.fp;
        cpu.registers[30] = r.lr;
        cpu.pc = r.pc;
        cpu.sp = r.sp;
        cpu.nzcv = r.pstate & 0xf0000000U;
        cpu.pstate_dit = r.pstate & (1U << 24);
        cpu.pstate_daif = (r.pstate >> 6) & 15;
        cpu.tls = tls;
        uml::runtime::clear_entry_monitor(cpu);
        cpu.defer_fp_load(fp.vectors, fp.fpcr, fp.fpsr, mask);
    }
    ExecutionRequest req{cpu, state.memory, &state.memory, generation, 2048};
    req.single_step = (r.pstate & (1U << 21)) != 0;
    if (compat) {
        auto result = state.engine->run_aarch32(req);
        arm64::restore_native_fp_environment(cpu);
        a32::save_a32_cpu(cpu, r, fp, tls);
        return a32::exit_event(r, cpu, result, false);
    }
    req.boundary = signal_return;
    auto result = state.engine->run(req);
    arm64::restore_native_fp_environment(cpu);
    std::copy_n(cpu.registers.begin(), 29, r.x);
    r.fp = cpu.registers[29];
    r.lr = cpu.registers[30];
    r.pc = cpu.pc;
    r.sp = cpu.sp;
    r.pstate = (r.pstate & ~0xf10003c0U) | cpu.nzcv |
        (cpu.pstate_dit ? 1U << 24 : 0) | ((cpu.pstate_daif & 15U) << 6);
    tls = cpu.tls;
    r.svcr = 0;
    r.fpmr = 0;
    fp.fpcr = cpu.effective_fpcr();
    fp.fpsr = cpu.effective_fpsr();
    if (cpu.fp_dirty) std::memcpy(fp.vectors, cpu.vectors.data(), sizeof(fp.vectors));
    switch (result.reason) {
    case ExitReason::system_call: return DARWIN_UML_EVENT_SYSCALL;
    case ExitReason::memory_fault: return uml::runtime::report_memory_fault(r, result.fault);
    case ExitReason::interrupt:
    case ExitReason::instruction_budget: return DARWIN_UML_EVENT_INTERRUPT;
    case ExitReason::illegal_instruction: return DARWIN_UML_EVENT_ILLEGAL_INSTRUCTION;
    case ExitReason::breakpoint:
    case ExitReason::single_step:
        r.fault.error_code = 0;
        r.fault.address = cpu.pc;
        r.fault.trap_number = result.reason == ExitReason::single_step ? 0x32 : 0;
        return DARWIN_UML_EVENT_BREAKPOINT;
    case ExitReason::pc_alignment:
        r.fault.error_code = 0;
        r.fault.address = result.fault.address;
        r.fault.trap_number = 0;
        return DARWIN_UML_EVENT_PC_ALIGNMENT;
    case ExitReason::floating_point_trap:
        r.fault.error_code = result.syndrome;
        r.fault.address = cpu.pc;
        r.fault.trap_number = 0;
        return DARWIN_UML_EVENT_FLOATING_POINT_TRAP;
    default: return DARWIN_UML_EVENT_FATAL;
    }
}
} // namespace

extern "C" unsigned long harmosail_a32_hwcap(unsigned word) {
    const auto &caps = capabilities();
    return caps.fp16 && word < 2 ? uml::cpu::arm64::detail::guest_compat_hwcaps(caps)[word] : 0;
}

extern "C" int harmosail_full_enter(void *gp, void *fp, unsigned long size,
        unsigned long generation, unsigned long *tls) noexcept {
    if (!gp || !fp || !tls || size < sizeof(darwin_uml_guest_fp_registers))
        return DARWIN_UML_EVENT_FATAL;
    try {
        return enter(*static_cast<darwin_uml_guest_registers *>(gp),
                     *static_cast<darwin_uml_guest_fp_registers *>(fp), generation, *tls);
    } catch (...) {
        return DARWIN_UML_EVENT_FATAL;
    }
}
