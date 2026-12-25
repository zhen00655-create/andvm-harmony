// SPDX-License-Identifier: GPL-2.0-or-later
#include "cpu/arm64/engine_adapters.hpp"
#include "cpu/engine.hpp"
#include "memory/static_guest_memory.hpp"
#include "uml_darwin_static_mmu.h"
#include <cassert>
#include <cstdio>
#include <cstdint>
#include <sys/mman.h>
#include <unistd.h>

int main() {
    constexpr unsigned long generation = 7;
    constexpr unsigned long pc = 0x10000;
    constexpr std::uint32_t code[] = {0xd2800500, 0x91000800, 0xd4000001}; // mov x0,40; add x0,x0,2; svc #0
    auto *file = std::tmpfile();
    assert(file && ftruncate(fileno(file), 4096) == 0);
    assert(pwrite(fileno(file), code, sizeof(code), 0) == sizeof(code));
    auto *va = reinterpret_cast<void *>(pc);
    assert(darwin_uml_static_vm_activate(generation) == 0);
    assert(darwin_uml_static_vm_map_generation(generation, va, fileno(file), 0, 4096,
                                               PROT_READ | PROT_EXEC, 1, 0) == 0);
    void *host = nullptr;
    assert(darwin_uml_static_vm_translate(generation, pc, DARWIN_UML_STATIC_WRITE, &host)
           == DARWIN_UML_STATIC_PERMISSION);
    auto engine = uml::cpu::arm64::detail::make_gadget_engine({});
    uml::cpu::arm64::CpuState cpu{};
    uml::memory::StaticGuestMemory memory;
    memory.set_generation(generation);
    cpu.pc = pc;
    uml::cpu::ExecutionRequest request{cpu, memory, &memory, generation, 64};
    const auto run = engine->run(request);
    assert(run.reason == uml::cpu::ExitReason::system_call && cpu.registers[0] == 42);
    assert(darwin_uml_static_vm_unmap_generation(generation, va, 4096) == 0);
    cpu.pc = pc;
    const auto fault = engine->run(request);
    assert(fault.reason == uml::cpu::ExitReason::memory_fault && fault.fault.address == pc);
    assert(darwin_uml_static_vm_destroy(generation) == 0);
    assert(darwin_uml_static_vm_generation_live(generation) == 0);
    std::fclose(file);
    std::puts("Kernarium executed ARM64 arithmetic and SVC; denied a write and faulted after unmap.");
}
