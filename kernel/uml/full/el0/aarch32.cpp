// SPDX-License-Identifier: GPL-2.0-or-later
#include "cpu/arm64/aarch32/semantics.hpp"
#include "cpu/arm64/id_registers.hpp"
#include "runtime/aarch32_guest.hpp"
#include <asm/hwcap.h>
#include <sys/auxv.h>

#include "dispatch.h"
extern "C" void harmosail_poll_stop(void);

namespace {
namespace arm = uml::cpu::arm64;
namespace a32 = arm::aarch32;
namespace entry = uml::runtime::aarch32;

// All semantic translation units are built with Armv8 crypto and FP16. Expose
// the same supported instructions in both the decoder and the Linux auxv.
const uml::cpu::HostCapabilities &capabilities() {
    static const auto result = [] {
        uml::cpu::HostCapabilities host{};
        const auto hw = getauxval(AT_HWCAP);
        constexpr auto required = HWCAP_ASIMDHP | HWCAP_FPHP | HWCAP_AES | HWCAP_PMULL | HWCAP_SHA1 | HWCAP_SHA2;
        if ((hw & required) == required) {
            host.fp16 = host.aes = host.pmull = host.sha1 = host.sha2 = true;
            host.crc32 = (hw & HWCAP_CRC32) != 0;
        }
        return host;
    }();
    return result;
}

class Pages final : public a32::A32Memory {
public:
    explicit Pages(el0_dispatch *dispatch) : dispatch_(dispatch) {}
private:
    el0_dispatch *dispatch_;
    std::byte *translate(std::uint64_t addr, uml::memory::MemoryAccess access) noexcept override {
        return static_cast<std::byte *>(harmosail_el0_page(dispatch_, addr, static_cast<int>(access)));
    }
    // This interpreter fetches instructions from Linux pages on every step.
    void stored(std::byte *, std::size_t) noexcept override {}
};

uml::cpu::ExitReason reason(a32::StepEvent event) {
    using Reason = uml::cpu::ExitReason;
    switch (event) {
    case a32::StepEvent::supervisor_call: return Reason::system_call;
    case a32::StepEvent::breakpoint: return Reason::breakpoint;
    case a32::StepEvent::memory_fault: return Reason::memory_fault;
    case a32::StepEvent::pc_alignment: return Reason::pc_alignment;
    case a32::StepEvent::undefined: return Reason::illegal_instruction;
    default: return Reason::fatal;
    }
}
}

extern "C" unsigned long harmosail_a32_hwcap(unsigned word) {
    const auto &host = capabilities();
    return host.fp16 && word < 2 ? arm::detail::guest_compat_hwcaps(host)[word] : 0;
}

extern "C" int harmosail_enter_a32(darwin_uml_guest_registers *regs, darwin_uml_guest_fp_registers *fp,
                                 unsigned long *tls, el0_dispatch *dispatch) {
    if (!capabilities().fp16 || !entry::entry_is_valid(*regs)) return DARWIN_UML_EVENT_FATAL;
    arm::CpuState cpu{};
    Pages pages(dispatch);
    entry::load_a32_cpu(cpu, *regs, *fp, *tls, arm::fpcr_writable_mask);
    cpu.access_fp_state();
    static const auto profile = arm::a32_decode_profile(capabilities());
    uml::cpu::ExecutionResult result{uml::cpu::ExitReason::instruction_budget};
    for (unsigned count = 0; count < 2048; ++count) {
        const auto step = a32::step_a32(cpu, pages, profile);
        if (step.event == a32::StepEvent::retired) {
            if (!(regs->pstate & (1U << 21))) continue;
            result.reason = uml::cpu::ExitReason::single_step;
            break;
        }
        result.reason = reason(step.event);
        result.syndrome = step.syndrome;
        result.fault = {step.fault_address, step.access, step.alignment};
        break;
    }
    entry::save_a32_cpu(cpu, *regs, *fp, *tls);
    harmosail_poll_stop();
    return entry::exit_event(*regs, cpu, result, false);
}
