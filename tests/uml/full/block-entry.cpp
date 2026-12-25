// SPDX-License-Identifier: GPL-2.0-or-later
#include "uml_darwin_bridge.h"
#include "block_abi.h"
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <cstdlib>

extern "C" int harmosail_run_blocks(darwin_uml_guest_registers *, darwin_uml_guest_fp_registers *,
                                    unsigned long *, void *(*)(unsigned long, int));
namespace {
alignas(4096) uint32_t code[1024];
alignas(4096) uint32_t data[1024];
void *page(unsigned long address, int access)
{
    auto base = address & ~4095UL;
    if (base == 0x1000 && (access == 1 || access == 2)) return reinterpret_cast<char *>(code) + address % 4096;
    if (base == 0x2000 && access != 2) return reinterpret_cast<char *>(data) + address % 4096;
    if (base == 0x4000 && access == 2) return reinterpret_cast<char *>(data) + address % 4096;
    return nullptr;
}
}
int main()
{
    darwin_uml_guest_registers r{};
    darwin_uml_guest_fp_registers fp{};
    unsigned long tls = 0;
    code[0] = 0x91000400; // add x0,x0,#1
    code[1] = 0xb9000020; // str w0,[x1]
    code[2] = 0xb9400022; // ldr w2,[x1]
    code[3] = 0xd4000001; // SVC returns to the Linux ABI adapter
    r.pc = 0x1000; r.x[1] = 0x2000;
    auto run = [&] {
        for (unsigned i = 0; i < 1024; ++i) {
            int reason = harmosail_run_blocks(&r, &fp, &tls, page);
            if (reason != HARMOSAIL_BLOCK_COLD) return reason;
        }
        return int(DARWIN_UML_EVENT_FATAL);
    };
    if (run() || r.pc != 0x100c || r.x[2] != 1 || data[0] != 1) return 1;
    code[0] = 0x91001400; // add x0,x0,#5 at the same address
    r.pc = 0x1000;
    if (run() || r.x[2] != 6 || data[0] != 6) return 2;
    r.pc = 0x1000; r.x[1] = 0x3000;
    if (run() != DARWIN_UML_EVENT_FAULT || r.pc != 0x1004 || r.fault.address != 0x3000 ||
        r.fault.error_code != DARWIN_UML_FAULT_WRITE) return 3;
    r.pc = 0x1ffc; code[1023] = 0x91000400;
    if (run() != DARWIN_UML_EVENT_FAULT || r.pc != 0x2000 || r.fault.error_code != DARWIN_UML_FAULT_EXECUTE) return 4;
    code[0] = 0xb9000020; // overwrite the next instruction through a guest store
    code[1] = 0x91000442; // add x2,x2,#1
    code[2] = 0xd4000001;
    r.pc = 0x1000; r.x[1] = 0x1004; r.x[0] = 0x91001842; r.x[2] = 0;
    if (run() || r.pc != 0x1008 || r.x[2] != 6) return 5;
    // Fill a writable alias of a different page, then branch there and
    // overwrite the instruction after a store using the cached alias.
    code[0] = 0xb9000023; // str w3,[x1]
    code[1] = 0xd61f0080; // br x4
    data[0] = 0xb90000a0; // str w0,[x5]
    data[1] = 0x91000442; // add x2,x2,#1
    data[2] = 0xd4000001;
    r.pc = 0x1000; r.x[1] = 0x2010; r.x[4] = 0x4000; r.x[5] = 0x2004;
    r.x[0] = 0x91001c42; r.x[2] = 0; r.x[3] = 99;
    if (run() || r.pc != 0x4008 || r.x[2] != 7 || data[4] != 99) return 6;
    // Each taken edge loops to this exact block. The engine must yield and
    // resume at the right PC; the final non-taken edge returns to Linux.
    code[0] = 0x91000442; // add x2,x2,#1
    code[1] = 0xf1000400; // subs x0,x0,#1
    code[2] = 0x54ffffc1; // b.ne 0x1000
    code[3] = 0xd4000001;
    r.pc = 0x1000; r.x[0] = 250000; r.x[2] = 0;
    int result;
    unsigned yields = 0;
    while ((result = run()) == DARWIN_UML_EVENT_INTERRUPT && yields < 2048) ++yields;
    if (result || !yields || r.pc != 0x100c || r.x[0] || r.x[2] != 250000) return 7;
    // Warm a direct successor, then fault in the linked successor's second
    // instruction. The Linux fault frame must name the store, not the branch.
    code[0] = 0x14000002; // b 0x1008
    code[1] = 0xd4000001;
    code[2] = 0x91000442; // add x2,x2,#1
    code[3] = 0xb9000020; // str w0,[x1]
    code[4] = 0xd4000001;
    r.pc = 0x1000; r.x[1] = 0x2000; r.x[2] = 0;
    if (run() || r.pc != 0x1010 || r.x[2] != 1) return 8;
    r.pc = 0x1000; r.x[1] = 0x3000;
    if (run() != DARWIN_UML_EVENT_FAULT || r.pc != 0x100c ||
        r.fault.address != 0x3000 || r.x[2] != 2) return 9;
    // Change only the second word at a warmed direct target between kernel
    // entries. Following its old chain would raise the old store fault.
    code[3] = 0x91000842; // add x2,x2,#2
    r.pc = 0x1000; r.x[1] = 0x3000; r.x[2] = 0;
    if (run() || r.pc != 0x1010 || r.x[2] != 3) return 14;
    // Alternate real indirect call targets at one site; each returns through
    // its own saved X30, including after the site has learned both targets.
    code[0] = 0xd63f0080; // blr x4
    code[1] = 0xd4000001;
    code[4] = 0x91000442; // add x2,x2,#1
    code[5] = 0xd65f03c0; // ret
    code[8] = 0x91000842; // add x2,x2,#2
    code[9] = 0xd65f03c0;
    code[12] = 0x91000c42; // add x2,x2,#3
    code[13] = 0xd65f03c0;
    r.x[2] = 0;
    for (unsigned turn = 0; turn < 48; ++turn) {
        r.pc = 0x1000; r.x[4] = 0x1010 + (turn % 3) * 16;
        const auto flags = (turn & 15UL) << 28;
        r.pstate = flags;
        if (run() || r.pc != 0x1004 || r.lr != 0x1004 || r.pstate != flags) return 10;
    }
    if (r.x[2] != 96) return 11;
    // Reuse a trained target at the same VA with new bytes after a kernel return.
    code[12] = 0x91001442; // add x2,x2,#5
    r.pc = 0x1000; r.x[4] = 0x1030;
    if (run() || r.pc != 0x1004 || r.x[2] != 101) return 17;
    // A direct integer branch can enter a vector block before its caller
    // has touched FP. Begin each run with a different saved guest image.
    code[0] = 0x14000004;
    code[4] = 0x9e660001; // FMOV X1,D0
    code[5] = 0x9e670042; // FMOV D2,X2
    code[6] = 0xd4000001;
    for (uint64_t seed : {0x1234UL, 0x5678UL}) {
        auto *vectors = reinterpret_cast<unsigned char *>(fp.vectors);
        std::memcpy(vectors, &seed, sizeof(seed));
        r.pc = 0x1000; r.x[2] = seed + 3;
        if (run() || r.x[1] != seed) return 12;
        uint64_t written;
        std::memcpy(&written, vectors + 32, sizeof(written));
        if (written != seed + 3) return 13;
    }
    // Train enough targets in a page to reuse its cached direct edges.
    // After a Linux return, change an interior word in one of those blocks.
    for (unsigned i = 0; i < 10; ++i) {
        code[3*i] = 0x91000442; // add x2,x2,#1
        code[3*i+1] = 0x91000442;
        code[3*i+2] = 0x14000001; // b .+4
    }
    code[30] = 0xd4000001;
    for (unsigned i = 0; i < 5; ++i) {
        r.pc = 0x1000; r.x[2] = 0;
        if (run() || r.x[2] != 20 || r.pc != 0x1078) return 15;
    }
    code[22] = 0x91001442; // add x2,x2,#5 inside a cached successor
    r.pc = 0x1000; r.x[2] = 0;
    if (run() || r.x[2] != 24 || r.pc != 0x1078) return 16;
    std::puts("Kernarium ELF blocks: arithmetic, memory, fallback PC, code change, write fault, execute fault OK");
}
