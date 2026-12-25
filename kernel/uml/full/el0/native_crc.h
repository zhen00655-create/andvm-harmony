// SPDX-License-Identifier: GPL-2.0-only
#pragma once

/* The classifier checks the encoding, width and actual host capability.
 * Like the architectural Wd destination, the result clears the upper bits. */
__attribute__((target("crc")))
static void native_crc32(CPU *cpu, const PDEnt *e)
{
    u32 crc = reg_x(cpu, e->rn);
    u64 data = reg_x(cpu, e->rm);
    switch ((e->insn >> 10) & 7) {
    case 0: __asm__("crc32b %w0,%w1,%w2" : "=r"(crc) : "r"(crc), "r"(data)); break;
    case 1: __asm__("crc32h %w0,%w1,%w2" : "=r"(crc) : "r"(crc), "r"(data)); break;
    case 2: __asm__("crc32w %w0,%w1,%w2" : "=r"(crc) : "r"(crc), "r"(data)); break;
    case 3: __asm__("crc32x %w0,%w1,%2"  : "=r"(crc) : "r"(crc), "r"(data)); break;
    case 4: __asm__("crc32cb %w0,%w1,%w2" : "=r"(crc) : "r"(crc), "r"(data)); break;
    case 5: __asm__("crc32ch %w0,%w1,%w2" : "=r"(crc) : "r"(crc), "r"(data)); break;
    case 6: __asm__("crc32cw %w0,%w1,%w2" : "=r"(crc) : "r"(crc), "r"(data)); break;
    case 7: __asm__("crc32cx %w0,%w1,%2"  : "=r"(crc) : "r"(crc), "r"(data)); break;
    }
    set_x(cpu, e->rd, crc);
}
