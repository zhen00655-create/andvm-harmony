// SPDX-License-Identifier: GPL-2.0-only
// Exercise sequential fetch across guest page and decode-table boundaries.
#include "dispatch.h"
#include "uml_darwin_bridge.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { page_size = 4096, words = page_size / 4, first_va = 0x3f000 };
static uint32_t first[words], second[words];
static int second_executable, second_readable = 1, second_writable = 1;

void *harmosail_user_page(unsigned long va, int access)
{
    unsigned long base = va & ~(unsigned long)(page_size - 1);
    if (base == first_va && access == 2)
        return (char *)first + (va - base);
    if (base == first_va + page_size && ((access == 0 && second_readable) || (access == 1 && second_writable) || (access == 2 && second_executable)))
        return (char *)second + (va - base);
    return NULL;
}

/* Simulate a task switch at the same VA across kernel entries. */
static unsigned long dispatch_identity = 1;
void *harmosail_user_page_cached(void **cookie, unsigned long va, int access)
{
    if (!*cookie) *cookie = (void *)(uintptr_t)dispatch_identity;
    if ((uintptr_t)*cookie != dispatch_identity) abort();
    return harmosail_user_page(va, access);
}

#ifdef HS_TEST_IMMUTABLE_GROUPS
static uint64_t frame_serial;
static unsigned stamp_queries;
uint64_t harmosail_code_stamp(unsigned long mm, unsigned long va, const void *bytes)
{
    if (mm != 9 || va != first_va + page_size || bytes != second) return 0;
    ++stamp_queries;
    return frame_serial;
}
#endif

void harmosail_poll_stop(void) {}
int harmosail_enter_a32(struct darwin_uml_guest_registers *r, struct darwin_uml_guest_fp_registers *f,
                        unsigned long *tls, struct el0_dispatch *dispatch)
{
    abort();
}

#ifdef HARMOSAIL_KERNARIUM_BLOCKS
#include "block_abi.h"
#ifdef HS_TEST_CALL_HANDOFF
uint64_t harmosail_code_stamp(unsigned long generation, unsigned long va, const void *bytes)
{
    return generation == 1 && va == first_va + page_size && bytes == second ? 1 : 0;
}
#endif
static uint64_t hot_target = UINT64_MAX, hot_branch = UINT64_MAX;
void harmosail_warm_loop(uint64_t pc, uint64_t branch_pc)
{
    hot_target = pc;
    hot_branch = branch_pc;
}
int harmosail_run_blocks(struct darwin_uml_guest_registers *r, struct darwin_uml_guest_fp_registers *f,
                         unsigned long *tls, void *(*translate)(unsigned long, int))
{
    return HARMOSAIL_BLOCK_COLD;
}
#endif

int main(void)
{
    struct darwin_uml_guest_registers regs = {0};
    struct darwin_uml_guest_fp_registers fp = {0};
    unsigned long tls = 0;
    const unsigned long edge = first_va + page_size;
    first[words - 1] = 0x91000400;   // ADD X0, X0, #1
    second[0] = 0x14000002;         // B +8
    second[1] = 0xd4200000;         // BRK #0, skipped
    second[2] = 0xb9000022;         // STR W2, [X1]
    second[3] = 0xd4200000;         // replaced by SVC before it is fetched
    regs.pc = edge - 4;
    int event = darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 0, &tls);
    if (event != DARWIN_UML_EVENT_FAULT || regs.pc != edge || regs.fault.address != edge || regs.x[0] != 1)
        return 1;
    second_executable = 1;
    regs.pc = edge - 4;
    regs.x[1] = edge + 12;
    regs.x[2] = 0xd4000001;         // SVC #0
    event = darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 0, &tls);
    if (event != DARWIN_UML_EVENT_SYSCALL || regs.pc != edge + 16 || regs.x[0] != 2)
        return 2;
    regs.pc = edge - 4;
    regs.pstate |= 1U << 21;
    event = darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 0, &tls);
    if (event != DARWIN_UML_EVENT_BREAKPOINT || regs.pc != edge || regs.x[0] != 3)
        return 3;
    // The backward conditional branch follows a flag producer. The third
    // compare falls through. A single step must stop before the branch.
    first[0] = 0xf1000400;        // SUBS X0, X0, #1
    first[1] = 0x54ffffe1;        // B.NE -4
    first[2] = 0xd4000001;        // SVC #0
    regs.pc = first_va;
    regs.x[0] = 3;
    event = darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 0, &tls);
    if (event != DARWIN_UML_EVENT_BREAKPOINT || regs.pc != first_va + 4 || regs.x[0] != 2)
        return 4;
    regs.pstate &= ~(1U << 21);
    event = darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 0, &tls);
    if (event != DARWIN_UML_EVENT_SYSCALL || regs.pc != first_va + 12 || regs.x[0])
        return 5;
    first[words - 1] = first[0];
    regs.pc = edge - 4;
    regs.x[0] = 1;
    second_executable = 0;
    event = darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 0, &tls);
    if (event != DARWIN_UML_EVENT_FAULT || regs.pc != edge || regs.x[0])
        return 6;
    // Exercise all CRC widths and polynomials with a known software model.
    for (unsigned form = 0; form < 8; ++form) {
        unsigned width = 1U << (form & 3);
        uint64_t data = UINT64_C(0xbedac09118274f33);
        uint32_t acc = 0x728f6e1d, poly = form < 4 ? 0xedb88320u : 0x82f63b78u;
        first[0] = 0x1ac24020u | (form << 10) | (width == 8 ? 1u << 31 : 0);
        first[1] = 0xd4000001;
        regs.pc = first_va; regs.x[1] = acc; regs.x[2] = data;
        for (unsigned nbit = 0; nbit < width * 8; ++nbit) {
            acc = (acc >> 1) ^ (((acc ^ data) & 1) ? poly : 0);
            data >>= 1;
        }
        event = darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 0, &tls);
        if (event != DARWIN_UML_EVENT_SYSCALL || regs.x[0] != acc)
            return 7;
    }
    // A pair inside a permitted page and a pair that straddles its end.
    // The first store is observable on the second fault. A faulting LDP
    // commits neither integer destination.
    first[0] = 0xa9000820; // STP X0,X2,[X1]
    first[1] = first[0];   // repeat with a cached write translation
    first[2] = 0xa9401424; // LDP X4,X5,[X1]
    first[3] = first[2];   // repeat with a cached read translation
    first[4] = 0xd4000001;
    regs.pc = first_va;
    regs.x[0] = UINT64_C(0x123456789abcdef0);
    regs.x[2] = UINT64_C(0xfedcba9876543210);
    regs.x[1] = edge + 8;
    event = darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 0, &tls);
    if (event != DARWIN_UML_EVENT_SYSCALL || regs.x[4] != regs.x[0] || regs.x[5] != regs.x[2])
        return 8;
    regs.pc = first_va;
    regs.x[1] = edge + page_size - 8;
    event = darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 0, &tls);
    uint64_t first_store;
    memcpy(&first_store, &second[words - 2], sizeof(first_store));
    if (event != DARWIN_UML_EVENT_FAULT || regs.pc != first_va ||
        regs.fault.address != edge + page_size || first_store != regs.x[0])
        return 9;
    regs.pc = first_va + 8;
    regs.x[4] = 55; regs.x[5] = 66;
    event = darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 0, &tls);
    if (event != DARWIN_UML_EVENT_FAULT || regs.x[4] != 55 || regs.x[5] != 66)
        return 10;
    // LDADD X3,X4,[X2]. Its write and previous value both matter.
    // A misaligned atomic must signal the original instruction and address.
    first[0] = 0xf8230044; first[1] = 0xd4000001;
    uint64_t value = 42;
    memcpy(&second[8], &value, sizeof(value));
    regs.pc = first_va; regs.x[2] = edge + 32; regs.x[3] = 5;
    event = darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 0, &tls);
    memcpy(&value, &second[8], sizeof(value));
    if (event != DARWIN_UML_EVENT_SYSCALL || value != 47 || regs.x[4] != 42)
        return 11;
    regs.pc = first_va; ++regs.x[2];
    event = darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 0, &tls);
    if (event != DARWIN_UML_EVENT_DATA_ALIGNMENT || regs.pc != first_va || regs.fault.address != edge + 33)
        return 12;
    // Linux can resolve an aligned atomic write by copying a private page.
    // The fault must leave both the return register and the old page intact.
    second_writable = 0;
    uint64_t old_value;
    memcpy(&old_value, &second[8], sizeof(old_value));
    regs.pc = first_va; regs.x[2] = edge + 32; regs.x[3] = 3; regs.x[4] = 99;
    event = darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 0, &tls);
    uint64_t actual;
    memcpy(&actual, &second[8], sizeof(actual));
    if (event != DARWIN_UML_EVENT_FAULT || regs.pc != first_va || regs.fault.address != edge + 32 ||
        !(regs.fault.error_code & DARWIN_UML_FAULT_WRITE) || regs.x[4] != 99 || actual != old_value)
        return 30;
    second_writable = 1;
    event = darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 0, &tls);
    memcpy(&actual, &second[8], sizeof(actual));
    if (event != DARWIN_UML_EVENT_SYSCALL || regs.x[4] != old_value || actual != old_value + 3)
        return 31;
    // A table scanner's LDRB / CMP #127 / B.HI. Both edges and all
    // four condition flags remain observable after the sequence.
    first[0] = 0x39400020;
    first[1] = 0x7101fc1f;
    first[2] = 0x54000048;
    first[3] = 0x91000463; // ADD X3,X3,#1
    first[4] = 0xd4000001;
    regs.x[1] = edge + 32; regs.x[3] = 0;
    for (unsigned i = 0; i < 2; ++i) {
        second[8] = i ? 128 : 127;
        regs.pc = first_va;
        event = darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 0, &tls);
        if (event != DARWIN_UML_EVENT_SYSCALL || regs.x[0] != second[8] || regs.x[3] != 1 ||
            (regs.pstate & 0xf0000000U) != (i ? 0x20000000U : 0x60000000U))
            return 13;
    }
    ++dispatch_identity;
    // Revoke read and write separately between two EL0 entries at the
    // same guest PC and VA. Neither carrier translation may survive.
    second_readable = 0;
    regs.pc = first_va;
    event = darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 0, &tls);
    if (event != DARWIN_UML_EVENT_FAULT || regs.pc != first_va || regs.fault.address != edge + 32)
        return 14;
    second_readable = 1;
    first[0] = 0xb9000020; first[1] = 0xd4000001;
    regs.pc = first_va; regs.x[0] = 37;
    if (darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 0, &tls) != DARWIN_UML_EVENT_SYSCALL || second[8] != 37)
        return 15;
    second_writable = 0; regs.pc = first_va; regs.x[0] = 19;
    event = darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 0, &tls);
    if (event != DARWIN_UML_EVENT_FAULT || regs.pc != first_va || second[8] != 37)
        return 16;
#ifdef HARMOSAIL_KERNARIUM_BLOCKS
    // The C decoder should hand a repeated loop to the block tier after
    // its taken branch and before executing its target a second time.
    first[0] = 0x91000442; // add x2,x2,#1
    first[1] = 0xf1000400; // subs x0,x0,#1
    first[2] = 0x54ffffc1; // b.ne first_va
    first[3] = 0xd4000001;
    regs.pc = first_va; regs.x[0] = 30; regs.x[2] = 0;
    event = darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 0, &tls);
    if (event != DARWIN_UML_EVENT_INTERRUPT || hot_target != first_va || hot_branch != first_va + 8 ||
        regs.pc != first_va || regs.x[0] != 6 || regs.x[2] != 24)
        return 17;
    event = darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 0, &tls);
    if (event != DARWIN_UML_EVENT_SYSCALL || regs.x[0] || regs.x[2] != 30)
        return 18;
#endif
    // ADRP + unshifted ADD uses the guest PC page, preserves flags and
    // writes both destinations. Single-step, and a second page with no X
    // permission, must stop before the ADD.
    first[0] = 0x90000005; // adrp x5, current page
    first[1] = 0x910064a6; // add x6, x5, #25
    first[2] = 0xd4000001;
    regs.pc = first_va;
    regs.pstate = 0xa0000000U | (1U << 21);
    regs.x[6] = 123;
    if (darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 0, &tls) != DARWIN_UML_EVENT_BREAKPOINT ||
        regs.x[5] != first_va || regs.x[6] != 123 || regs.pc != first_va + 4) return 41;
    regs.pstate &= ~(1U << 21);
    regs.pc = first_va;
    if (darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 0, &tls) != DARWIN_UML_EVENT_SYSCALL ||
        regs.x[5] != first_va || regs.x[6] != first_va + 25 || regs.pc != first_va + 12 ||
        (regs.pstate & 0xf0000000U) != 0xa0000000U) return 42;
    first[1] = 0x910064bf; // add sp, x5, #25
    regs.pc = first_va;
    if (darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 0, &tls) != DARWIN_UML_EVENT_SYSCALL ||
        regs.sp != first_va + 25) return 43;
    first[words - 1] = first[0];
    regs.pc = edge - 4;
    second_executable = 0;
    if (darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 0, &tls) != DARWIN_UML_EVENT_FAULT ||
        regs.pc != edge || regs.fault.address != edge || regs.x[5] != first_va) return 44;
#ifdef HS_TEST_CALL_HANDOFF
    // The eighth cross-page BL yields before its target, with LR and all
    // completed work visible. Revoke X before resuming the saved PC.
    second_executable = 1;
    first[0] = 0x94000400;  // bl second page
    first[1] = 0xf1000442;  // subs x2, x2, #1
    first[2] = 0x54ffffc1;  // b.ne first_va
    first[3] = 0xd4000001;
    second[0] = 0x91000421; // add x1, x1, #1
    second[1] = 0xd65f03c0; // ret
    regs.pc = first_va; regs.sp = 0x100000;
    regs.x[1] = 0; regs.x[2] = 10;
    if (darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 1, &tls) != DARWIN_UML_EVENT_INTERRUPT ||
        regs.pc != edge || regs.lr != first_va + 4 || regs.x[1] != 7 || regs.x[2] != 3)
        return 45;
    second_executable = 0;
    if (darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 1, &tls) != DARWIN_UML_EVENT_FAULT ||
        regs.pc != edge || regs.fault.address != edge || regs.x[1] != 7) return 46;
    second_executable = 1;
    if (darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 1, &tls) != DARWIN_UML_EVENT_SYSCALL ||
        regs.x[1] != 10 || regs.x[2] != 0) return 47;
#endif
    // Visit the second page, replace its first instruction from the other
    // page, then branch back within the same decoder dispatch.
    second_executable = second_writable = 1;
    second[0] = 0x91000400; // add x0, x0, #1
    second[1] = 0x17fffbff; // b first_va
    first[0] = 0xb9000022;  // str w2, [x1]
    first[1] = 0x140003ff;  // b second page
    regs.pc = edge; regs.pstate = 0; regs.sp = 0x100000;
    regs.x[0] = 0; regs.x[1] = edge; regs.x[2] = 0xd4000001;
    if (darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 0, &tls) != DARWIN_UML_EVENT_SYSCALL ||
        regs.x[0] != 1 || regs.pc != edge + 4 || second[0] != 0xd4000001) return 48;
    second_executable = 0;
    regs.pc = edge;
    if (darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 0, &tls) != DARWIN_UML_EVENT_FAULT ||
        regs.pc != edge || regs.fault.address != edge) return 49;
#ifdef HS_TEST_IMMUTABLE_GROUPS
    // Exercise reuse after leaving the decoder, then replace the frame at
    // the same VA with a new identity. A later writable mapping has no proof.
    second_executable = 1;
    for (unsigned run = 0; run < 4; ++run) {
        unsigned delta = run < 2 ? 1 : run == 2 ? 2 : 3;
        frame_serial = run < 2 ? 10 : run == 2 ? 11 : 0;
        second[6] = 0x91000000 | (delta << 10); // add x0,x0,#delta
        second[7] = 0x91000400;
        second[8] = 0xd4000001;
        regs.pc = edge + 24; regs.x[0] = 0; regs.pstate = 0;
        if (darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 9, &tls) != DARWIN_UML_EVENT_SYSCALL ||
            regs.x[0] != delta + 1 || regs.pc != edge + 36) return 50;
    }
    if (stamp_queries < 4) return 51;
    second_executable = 0;
    regs.pc = edge + 24;
    if (darwin_uml_enter_guest(&regs, &fp, sizeof(fp), 9, &tls) != DARWIN_UML_EVENT_FAULT ||
        regs.fault.address != edge + 24) return 52;
#endif
    puts("EL0 OK: execute fault, page and cache boundary, branch, code write, single step");
    return 0;
}
