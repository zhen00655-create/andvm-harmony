// SPDX-License-Identifier: GPL-2.0-only
/* A decoded hash instruction operates only on guest vector registers.
 * Select a native handler only when the host advertises its instruction set. */
#pragma once
#include <arm_neon.h>
#include <asm/hwcap.h>
#include <sys/auxv.h>

static unsigned sha_op(u32 insn)
{
    unsigned op;
    switch (insn & 0xfffffc00u) {
    case 0x5e282800: op = PD_SHA256SU0; break;
    case 0xcec08000: op = PD_SHA512SU0; break;
    default:
        switch (insn & 0xffe0fc00u) {
        case 0x5e004000: op = PD_SHA256H; break;
        case 0x5e005000: op = PD_SHA256H2; break;
        case 0x5e006000: op = PD_SHA256SU1; break;
        case 0xce608000: op = PD_SHA512H; break;
        case 0xce608400: op = PD_SHA512H2; break;
        case 0xce608800: op = PD_SHA512SU1; break;
        default: return PD_GENERIC;
        }
    }
    unsigned long required = op < PD_SHA512H ? HWCAP_SHA2 : HWCAP_SHA512;
    return getauxval(AT_HWCAP) & required ? op : PD_GENERIC;
}

__attribute__((target("sha2")))
static void native_sha256(CPU *c, const PDEnt *e)
{
    uint32x4_t d = vld1q_u32(c->v[e->rd].s), n = vld1q_u32(c->v[e->rn].s);
    uint32x4_t m = vld1q_u32(c->v[e->rm].s);
    switch (e->op) {
    case PD_SHA256H:   __asm__("sha256h %q0, %q1, %2.4s" : "+w"(d) : "w"(n), "w"(m)); break;
    case PD_SHA256H2:  __asm__("sha256h2 %q0, %q1, %2.4s" : "+w"(d) : "w"(n), "w"(m)); break;
    case PD_SHA256SU0: __asm__("sha256su0 %0.4s, %1.4s" : "+w"(d) : "w"(n)); break;
    case PD_SHA256SU1: __asm__("sha256su1 %0.4s, %1.4s, %2.4s" : "+w"(d) : "w"(n), "w"(m)); break;
    }
    vst1q_u32(c->v[e->rd].s, d);
}

__attribute__((target("sha3")))
static void native_sha512(CPU *c, const PDEnt *e)
{
    uint64x2_t d = vld1q_u64(c->v[e->rd].d), n = vld1q_u64(c->v[e->rn].d);
    uint64x2_t m = vld1q_u64(c->v[e->rm].d);
    switch (e->op) {
    case PD_SHA512H:   __asm__("sha512h %q0, %q1, %2.2d" : "+w"(d) : "w"(n), "w"(m)); break;
    case PD_SHA512H2:  __asm__("sha512h2 %q0, %q1, %2.2d" : "+w"(d) : "w"(n), "w"(m)); break;
    case PD_SHA512SU0: __asm__("sha512su0 %0.2d, %1.2d" : "+w"(d) : "w"(n)); break;
    case PD_SHA512SU1: __asm__("sha512su1 %0.2d, %1.2d, %2.2d" : "+w"(d) : "w"(n), "w"(m)); break;
    }
    vst1q_u64(c->v[e->rd].d, d);
}
