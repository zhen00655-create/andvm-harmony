// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

// The six-instruction compiler runtime helpers keep the input in x16, the
// old value in x0, the new value in x17 and the store status in w15.
// Match the four words starting at the load. RET remains a separate guest
// instruction. No other register assignment or ordering is accepted here.
template<class Word>
void complete_relaxed_rmw(CpuState &cpu, void *address, bool add)
{
    auto *value = static_cast<Word *>(address);
    auto input = static_cast<Word>(cpu.registers[16]);
    Word old = add ? __atomic_fetch_add(value, input, __ATOMIC_RELAXED)
                   : __atomic_fetch_or(value, input, __ATOMIC_RELAXED);
    cpu.registers[0] = old;
    cpu.registers[17] = add ? static_cast<Word>(old + input) : static_cast<Word>(old | input);
    cpu.registers[15] = 0;
    cpu.clear_exclusive_monitor();
    cpu.pc += 16;
}

using RamCheck = int (*)(const void *, unsigned long long *);
bool try_exclusive_loop(CpuState &cpu, const uint32_t *code, unsigned offset, Context &ctx,
                        RamCheck check_ram, const void *&last_ram_page)
{
    if (offset > page_size / 4 - 4 || !check_ram) return false;
    const auto words = code + offset;
    bool wide = words[0] == 0xc85f7c20; // LDXR X0,[X1]
    if (!wide && words[0] != 0x885f7c20) return false;
    uint32_t size = wide ? 0x80000000U : 0;
    bool add = words[1] == (size | 0x0b100011U);
    if ((!add && words[1] != (size | 0x2a100011U)) ||
        words[2] != (wide ? 0xc80f7c31U : 0x880f7c31U) ||
        words[3] != 0x35ffffafU || cpu.exclusive_key || cpu.exclusive_size)
        return false;
    // Resolve both access types without modifying the TLB or recording a
    // speculative fault. COW, devices, protected aliases and misalignment
    // resume at the original LDXR and retain the original store fault PC.
    const auto address = cpu.registers[1];
    if (address >> 55 || address & (wide ? 7 : 3)) return false;
    const auto base = address & ~uint64_t(page_size - 1);
    void *host = ctx.page(base, 0);
    if (!host || ctx.page(base, 1) != host) return false;
    const auto hash = Context::hash(host);
    if (ctx.protected_pages[hash >> 6] & (uint64_t{1} << (hash & 63))) return false;
    if (host != last_ram_page) {
        unsigned long long backing{};
        if (check_ram(host, &backing) < 0) return false;
        last_ram_page = host;
    }
    auto *data = static_cast<char *>(host) + (address - base);
    if (wide) complete_relaxed_rmw<uint64_t>(cpu, data, add);
    else complete_relaxed_rmw<uint32_t>(cpu, data, add);
    return true;
}
