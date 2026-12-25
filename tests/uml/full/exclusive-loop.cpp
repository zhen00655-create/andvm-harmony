// SPDX-License-Identifier: GPL-2.0-or-later
#include <array>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <thread>
#include <vector>

namespace {
constexpr unsigned page_size = 4096;
struct CpuState {
    std::array<uint64_t, 31> registers{};
    uint64_t exclusive_key{}, exclusive_size{}, pc{};
    void clear_exclusive_monitor() { exclusive_key = exclusive_size = 0; }
};
alignas(page_size) std::array<uint64_t, 512> memory;
alignas(page_size) std::array<uint64_t, 512> alias;
constexpr uint64_t base = 0x81000;
struct Context {
    std::array<uint64_t, 1> protected_pages{};
    bool write = true, split = false;
    static unsigned hash(const void *) { return 3; }
    void *page(uint64_t address, int access) {
        if (address != base || (access == 1 && !write)) return nullptr;
        return access == 1 && split ? alias.data() : memory.data();
    }
};
#include "exclusive_loop.hpp"
int normal(const void *page, unsigned long long *) { return page == memory.data() ? 7 : -1; }
int device(const void *, unsigned long long *) { return -1; }
}

int main()
{
    constexpr uint32_t words[] = {0xc85f7c20, 0x8b100011, 0xc80f7c31, 0x35ffffaf};
    std::vector<std::thread> threads;
    constexpr unsigned workers = 4, iterations = 8192;
    // Independent carriers contend on the same simulated normal-RAM word.
    for (unsigned i = 0; i < workers; ++i) threads.emplace_back([&] {
        Context ctx;
        CpuState cpu;
        cpu.registers[1] = base;
        cpu.registers[16] = 1;
        const void *verified = nullptr;
        for (unsigned j = 0; j < iterations; ++j) {
            auto previous = cpu.pc;
            assert(try_exclusive_loop(cpu, words, 0, ctx, normal, verified));
            assert(!cpu.registers[15] && cpu.registers[17] == cpu.registers[0] + 1 &&
                   cpu.pc == previous + 16);
        }
    });
    for (auto &thread : threads) thread.join();
    assert(memory[0] == workers * iterations);

    Context ctx;
    CpuState cpu;
    cpu.registers[1] = base;
    const void *verified = nullptr;
    auto refused = [&](RamCheck check) {
        auto saved = cpu.registers;
        assert(!try_exclusive_loop(cpu, words, 0, ctx, check, verified));
        assert(!cpu.pc && saved == cpu.registers && memory[0] == workers * iterations);
    };
    refused(device);
    ctx.write = false; refused(normal);
    ctx.write = true; ctx.split = true; refused(normal);
    ctx.split = false; ctx.protected_pages[0] = 1 << 3; refused(normal);
    ctx.protected_pages[0] = 0; cpu.registers[1]++; refused(normal);
    cpu.registers[1] = base; cpu.exclusive_size = 4; refused(normal);
    cpu.exclusive_size = 0;
    // The end-of-page rejection precedes any lookahead into a second page.
    assert(!try_exclusive_loop(cpu, words, 1022, ctx, normal, verified));
}
