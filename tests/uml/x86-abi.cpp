// SPDX-License-Identifier: GPL-2.0-or-later
#include "cpu/x86_64/gadgets/executor.hpp"
#include "cpu/x86_64/gadgets/program.hpp"
#include "require.hpp"
#include "guest_memory.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <limits>
#include <initializer_list>

namespace {
using namespace uml::cpu::x86_64;
using uml::testing::require;

using Access = uml::memory::MemoryAccess;
std::array<std::byte, 4096> text_page, data_page;

// Deliberately disjoint policy for the two guest pages.
void* resolve(unsigned long va, int access)
{
    if (va < 4096 && access != static_cast<int>(Access::write))
        return text_page.data() + va;
    if (va >= 4096 && va < 8192 && access != static_cast<int>(Access::execute))
        return data_page.data() + (va - 4096);
    return nullptr;
}

void verify_pages()
{
    harmosail::x86::GuestMemory memory(resolve);
    std::array<std::byte, 2> marker{std::byte{21}, std::byte{42}};
    require(memory.write(8190, marker), "mapped data store");
    require(!memory.write(8191, marker), "store into unmapped following page");
    require(data_page.back() == marker[1], "partial split store");
    require(memory.last_fault().address == 8192 && memory.last_fault().access == Access::write,
            "split store fault location");
    text_page.back() = marker[0];
    data_page.front() = marker[1];
    std::array<std::byte, 2> bytes{};
    require(memory.read(4095, bytes) && bytes == marker, "read across discontiguous guest pages");
    require(!memory.fetch(4096, marker) && memory.last_fault().access == Access::execute,
            "instruction fetch on data page");
    require(!memory.validate_access(std::numeric_limits<std::uint64_t>::max(), 2, Access::read),
            "address range wrapped");
    require(!memory.atomic_pointer(4095, 2, Access::read), "direct pointer crosses a page");
}

void verify(ExecutionMode mode, std::initializer_list<std::uint8_t> code,
            std::uint64_t expected)
{
    harmosail::x86::GuestMemory memory(resolve);
    std::transform(code.begin(), code.end(), text_page.begin(),
                   [](std::uint8_t value) { return static_cast<std::byte>(value); });
    gadgets::Executor executor;
    executor.prepare(memory, 1, 1, 1);
    auto block = executor.select_program(memory, 0, mode, 64);
    require(block.program != nullptr, "x86 decoder produced no program");

    CpuState cpu{};
    cpu.execution_mode = mode;
    const auto result = gadgets::execute(*block.program, cpu, memory, 64);
    require(result.event == uml::cpu::EngineEvent::system_call, "expected a Linux syscall exit");
    const bool compat = mode == ExecutionMode::compat32;
    require(cpu.system_call_32bit == compat, "wrong Linux syscall ABI");
    require(cpu.rip == code.size(), "wrong return address");
    require(cpu.gpr(Register::rax) == expected, "incorrect arithmetic result");
    std::printf("%s register=%llu pc=%llu syscall=%s\n", compat ? "i386" : "x86_64",
                static_cast<unsigned long long>(cpu.gpr(Register::rax)),
                static_cast<unsigned long long>(cpu.rip), compat ? "int80" : "syscall");
}
}

int main()
{
    verify_pages();
    // mov rax, 0x1_0000_0000; add rax, 42; syscall
    verify(ExecutionMode::long64, {0x48, 0xb8, 0, 0, 0, 0, 1, 0, 0, 0,
                                  0x48, 0x83, 0xc0, 42, 0x0f, 0x05}, 0x10000002aULL);
    // mov eax, 41; inc eax (single-byte i386 opcode); int 0x80
    verify(ExecutionMode::compat32, {0xb8, 41, 0, 0, 0, 0x40, 0xcd, 0x80}, 42);
}
