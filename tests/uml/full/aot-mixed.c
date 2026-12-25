// SPDX-License-Identifier: GPL-2.0-only
#include "uml_darwin_bridge.h"
#include "dispatch.h"
#include "block_abi.h"
#include "aot_metrics.h"
#include <assert.h>
#include <asm/hwcap.h>
#include <sys/auxv.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef unsigned long word;
typedef struct darwin_uml_guest_registers Registers;
typedef struct darwin_uml_guest_fp_registers Vectors;
typedef word (*Rmw)(word, word *);
extern word hs_read_word(const word *), hs_read_again(const word *, const word *);
extern word hs_add32(word, word *), hs_or32(word, word *), hs_add64(word, word *), hs_or64(word, word *);
extern void hs_sha512(word *);
extern word hs_increment(word), hs_cross(word), hs_branch_boundary(word), hs_direct_state(word);
extern word hs_load_branches(const word *), hs_stack_bank(word *, word);
extern word hs_fp(word), hs_split_load(const void *), hs_split_word_pair(const void *);
extern word hs_pairs(word *, word), hs_bounce(word, word (*)(word)), hs_peer(word);
extern word hs_load_add(word *, word), hs_atomic_add(word *, word);
extern void harmosail_profile_batch(struct hs_aot_counts *);
extern void harmosail_enable_block_reuse(int);
extern word harmosail_aot_enters(void), harmosail_aot_test_cross_hits(void);
extern unsigned harmosail_bench_verdict_slots(void);
extern word harmosail_aot_test_stalled_steps(void);
extern void harmosail_aot_bind_disk(int);
extern int harmosail_run_blocks_stamped(Registers *, Vectors *, word *, void *(*)(word,int),
                                         word, uint64_t (*)(word,word,const void *));
static const word data_va = 0x88000, stop = 0x99000;
static const word mutable_code_va = 0xaa000;
static _Alignas(4096) uint32_t mutable_words[1024];
static _Alignas(4096) uint32_t stop_page[1024] = {0xd4000001};
static _Alignas(4096) word old_page[512], private_page[512];
static _Alignas(4096) unsigned char next_page[4096];
static int writable, cross_exec, next_readable, peer_exec = 1;
extern word harmosail_aot_test_resolved_targets(void);
static int deny_ram, replace_state_page, stack_aliases_code;
int harmosail_live_backing(const void *host, unsigned long long *offset)
{
    *offset = 0;
    return host == private_page && !deny_ram ? 3 : -1;
}
static word page(word p) { return p & ~4095UL; }

void *harmosail_user_page(word va, int access)
{
    if (stack_aliases_code && page(va) == data_va && access != 2)
        return (char *)mutable_words + (va - data_va);
    if (page(va) == data_va &&  access != 2 && (access != 1 || writable))
        return (char *)(writable ? private_page : old_page) + (va-data_va);
    if (page(va) == data_va + 4096 && access == 0 && next_readable)
        return next_page + (va & 4095);
    if (access != 2) return NULL;
    if (page(va) == page((word)hs_direct_state)) return (void *)va;
    if (page(va) == page((word)hs_direct_state + 16))
        return replace_state_page ? (void *)(page((word)hs_peer) + (va & 4095)) : (void *)va;
    if (page(va) == page((word)hs_peer)) return peer_exec ? (void *)va : NULL;
    if (va == stop) return stop_page;
    if (page(va) == mutable_code_va) return (char *)mutable_words + (va & 4095);
    if (page(va) == page((word)hs_branch_boundary) ||
        (cross_exec && page(va) == page((word)hs_branch_boundary + 4))) return (void *)va;
    if (page(va) == page((word)hs_increment) || page(va) == page((word)hs_cross) ||
        (cross_exec && page(va) == page((word)hs_cross + 4))) return (void *)va;
    return NULL;
}
void *harmosail_user_page_cached(void **cookie, word va, int access)
{
    return harmosail_user_page(va, access);
}
void harmosail_poll_stop(void) {}
int harmosail_enter_a32(Registers *r, Vectors *f, word *tls, struct el0_dispatch *d) { abort(); }
uint64_t harmosail_code_stamp(word mm, word va, const void *bytes)
{
    if (mm == 1 && replace_state_page && page(va) == page((word)hs_direct_state + 16) &&
        page((word)bytes) == page((word)hs_peer)) return page((word)hs_peer) >> 12;
    if (mm == 1 && va == stop && bytes == stop_page) return 1;
    return mm == 1 && (word)bytes == va && va != stop ? va >> 12 : 0;
}
static int dispatch(int mode, Registers *r)
{
    Vectors fp = {0};
    word tls = 0;
    for (unsigned i = 0; i < 1024; ++i) {
        int event = 0;
        if (mode && mode != 4)
            event = harmosail_run_blocks_stamped(r, &fp, &tls, harmosail_user_page, 1, harmosail_code_stamp);
        if (!event || event == HARMOSAIL_BLOCK_COLD)
            event = darwin_uml_enter_guest(r, &fp, sizeof(fp), 1, &tls);
        if (event != DARWIN_UML_EVENT_INTERRUPT) return event;
    }
    abort();
}
/* Unstamped code forces the normal decoder; the anonymous stack can alias
 * the instruction page. Encode only integer offset pairs based on SP. */
static uint32_t stack_pair(int load, int offset, unsigned first, unsigned second)
{
    return 0xa90003e0U | ((unsigned)load << 22) |
           (((unsigned)(offset / 8) & 127) << 15) | (second << 10) | first;
}
static void check_stack_pairs(void)
{
    Registers r = {0};
    Vectors fp = {0};
    word tls = 0;
    writable = 1;
    r.pc = mutable_code_va;
    r.sp = data_va + 32;
    r.lr = stop;
    r.x[0] = 101; r.x[1] = 202;
    mutable_words[0] = stack_pair(0, -32, 0, 1);
    mutable_words[1] = stack_pair(1, -32, 2, 3);
    mutable_words[2] = stack_pair(0, 0, 3, 31);
    mutable_words[3] = 0xd65f03c0; // ret
    r.pstate = 1U << 21;
    assert(darwin_uml_enter_guest(&r, &fp, sizeof(fp), 1, &tls) == DARWIN_UML_EVENT_BREAKPOINT &&
           r.pc == mutable_code_va + 4 && !r.x[2] && private_page[0] == 101 && private_page[1] == 202);
    r.pstate = 0; r.pc = mutable_code_va;
    assert(dispatch(0, &r) == DARWIN_UML_EVENT_SYSCALL && r.x[2] == 101 && r.x[3] == 202 &&
           private_page[4] == 202 && private_page[5] == 0);
    // The next store faults on its second word, after the first has landed.
    mutable_words[0] = stack_pair(0, -16, 0, 1);
    mutable_words[1] = stack_pair(0, 0, 3, 2);
    r.pc = mutable_code_va; r.sp = data_va + 4088;
    assert(dispatch(0, &r) == DARWIN_UML_EVENT_FAULT && r.pc == mutable_code_va + 4 &&
           r.fault.address == data_va + 4096 && private_page[509] == 101 &&
           private_page[510] == 202 && private_page[511] == 202);
    // A failed LDP keeps both destinations, including on the grouped path.
    mutable_words[1] = stack_pair(1, 0, 4, 5);
    next_readable = 0;
    r.pc = mutable_code_va; r.x[4] = 44; r.x[5] = 55;
    assert(dispatch(0, &r) == DARWIN_UML_EVENT_FAULT && r.pc == mutable_code_va + 4 &&
           r.fault.address == data_va + 4096 && r.x[4] == 44 && r.x[5] == 55);
    // The second store changes its own successor from STP to MOV; RET.
    mutable_words[0] = stack_pair(0, 64, 2, 3);
    mutable_words[1] = stack_pair(0, 8, 0, 1);
    mutable_words[2] = stack_pair(0, 80, 2, 3);
    mutable_words[3] = 0xd65f03c0;
    stack_aliases_code = 1;
    r.pc = mutable_code_va; r.sp = data_va; r.x[0] = 0xd65f03c0d2800546UL;
    assert(dispatch(0, &r) == DARWIN_UML_EVENT_SYSCALL && r.x[6] == 42);
    stack_aliases_code = 0; writable = 0;
    puts("stack pairs: mixed LDP/STP, single-step, split faults and live code alias passed");
}
static unsigned load_chains[2][2];
void harmosail_observe_load_chain(unsigned reuse, unsigned dependent)
{
    ++load_chains[reuse][dependent];
}

static void check_load_chains(int reuse)
{
    Registers r = {0};
    Vectors fp = {0};
    word tls = 0;
    writable = 0; next_readable = 0;
    r.sp = 0x80000; r.lr = stop; r.x[0] = data_va;
    mutable_words[0] = 0xb9400005; // ldr w5, [x0] warms the read translation
    mutable_words[1] = 0xf9400001; // ldr x1, [x0]
    mutable_words[2] = 0xf9400022; // ldr x2, [x1]
    mutable_words[3] = 0xd65f03c0;
    old_page[0] = data_va + 16;
    old_page[2] = 0x8182838485868788UL;
    for (int warm = 0; warm < 3; ++warm) {
        r.pc = mutable_code_va;
        assert(dispatch(0, &r) == DARWIN_UML_EVENT_SYSCALL &&
               r.x[1] == data_va + 16 && r.x[2] == old_page[2]);
    }
    assert(load_chains[reuse][1] > 0);
    // With a warm successor, single-step must still stop after the first LDR.
    r.pc = mutable_code_va + 4; r.pstate = 1U << 21; r.x[2] = 31;
    assert(darwin_uml_enter_guest(&r, &fp, sizeof(fp), 1, &tls) == DARWIN_UML_EVENT_BREAKPOINT &&
           r.pc == mutable_code_va + 8 && r.x[2] == 31);
    r.pstate = 0;
    // The first result survives a split second read whose upper page is denied.
    old_page[0] = data_va + 4092;
    old_page[511] = 0x1122334400000000UL;
    r.pc = mutable_code_va;
    assert(dispatch(0, &r) == DARWIN_UML_EVENT_FAULT && r.pc == mutable_code_va + 8 &&
           r.fault.address == data_va + 4096 && r.x[1] == old_page[0] && r.x[2] == 31);
    next_readable = 1;
    uint32_t upper = 0x55667788;
    memcpy(next_page, &upper, sizeof(upper));
    assert(dispatch(0, &r) == DARWIN_UML_EVENT_SYSCALL && r.x[2] == 0x5566778811223344UL);
    // Rewrite only the successor. A stale decoded LDR must never run here.
    mutable_words[2] = 0x91001c22; // add x2, x1, #7
    r.pc = mutable_code_va;
    assert(dispatch(0, &r) == DARWIN_UML_EVENT_SYSCALL && r.x[2] == old_page[0] + 7);
    // Independent LDUR with a signed offset from SP.
    mutable_words[2] = 0xf85f83e2; // ldur x2, [sp, #-8]
    r.sp = data_va + 24;
    for (int warm = 0; warm < 3; ++warm) {
        r.pc = mutable_code_va;
        assert(dispatch(0, &r) == DARWIN_UML_EVENT_SYSCALL && r.x[2] == old_page[2]);
    }
    assert(load_chains[reuse][0] > 0);
    // An LDR at the end of an executable page cannot consume the next page.
    mutable_words[1023] = mutable_words[1]; r.pc = mutable_code_va + 4092;
    assert(dispatch(0, &r) == DARWIN_UML_EVENT_FAULT && r.pc == mutable_code_va + 4096 &&
           r.fault.address == r.pc && r.x[1] == old_page[0]);
    puts("consecutive scalar reads: both dependencies, single-step, code rewrite, split read/retry and fetch boundary verified");
}
int main(int argc, char **argv)
{
    assert(argc == 4);
    assert(harmosail_bench_verdict_slots() == strtoul(argv[3], NULL, 10));
    printf("verdict slots=%u\n", harmosail_bench_verdict_slots());
    int mode = atoi(argv[1]);
    int fd = open(argv[2], O_RDONLY);
    assert(fd >= 0);
    /* Mode 3 disables cross-schedule reuse while keeping AOT selected. */
    harmosail_enable_block_reuse(mode != 3);
    harmosail_aot_bind_disk(mode >= 2 ? fd : -1);
    struct hs_aot_counts profile = {0};
    harmosail_profile_batch(&profile);
    close(fd);
    if (!mode && getenv("HARMOSAIL_CHECK_TLB_WRAP")) {
        Registers epoch = {0};
        writable = 0; old_page[0] = 0x55; private_page[0] = 0xaa;
        epoch.pc = (word)hs_read_word; epoch.x[0] = data_va; epoch.lr = stop;
        assert(dispatch(mode, &epoch) == DARWIN_UML_EVENT_SYSCALL && epoch.x[0] == 0x55);
        // Keep the read slot untouched until the same 12-bit epoch recurs.
        for (unsigned i = 1; i < strtoul(getenv("HARMOSAIL_CHECK_TLB_WRAP"), NULL, 10); ++i) {
            epoch.pc = stop;
            assert(dispatch(mode, &epoch) == DARWIN_UML_EVENT_SYSCALL);
        }
        writable = 1; epoch.pc = (word)hs_read_word; epoch.x[0] = data_va; epoch.lr = stop;
        assert(dispatch(mode, &epoch) == DARWIN_UML_EVENT_SYSCALL && epoch.x[0] == 0xaa);
        epoch.pc = (word)hs_read_again; epoch.x[0] = data_va;
        epoch.x[1] = (0xacUL << 56) | data_va; epoch.lr = stop;
        assert(dispatch(mode, &epoch) == DARWIN_UML_EVENT_SYSCALL && epoch.x[0] == 0xaa);
        epoch.pc = (word)hs_read_again; epoch.x[0] = data_va;
        epoch.x[1] = (1UL << 55) | data_va; epoch.lr = stop;
        assert(dispatch(mode, &epoch) == DARWIN_UML_EVENT_FAULT && epoch.pc == (word)hs_read_again + 4 &&
               epoch.fault.address == ((1UL << 55) | data_va));
        puts("wrapped translation, tagged read and higher unmapped VA verified");
    }
    // Exercise an initially zero decode slot and live rewrites on an unstamped page.
    Registers rewrite = {0};
    rewrite.pc = mutable_code_va; rewrite.lr = stop; rewrite.sp = 0x80000;
    assert(dispatch(mode, &rewrite) == DARWIN_UML_EVENT_ILLEGAL_INSTRUCTION && rewrite.pc == mutable_code_va);
    mutable_words[0] = 0xd28002a0;  // mov x0, #21
    mutable_words[1] = 0xd65f03c0;  // ret
    assert(dispatch(mode, &rewrite) == DARWIN_UML_EVENT_SYSCALL && rewrite.x[0] == 21);
    mutable_words[0] = 0;
    rewrite.pc = mutable_code_va;
    assert(dispatch(mode, &rewrite) == DARWIN_UML_EVENT_ILLEGAL_INSTRUCTION && rewrite.pc == mutable_code_va);
    // Warm a load with no adjacent compare, then change only its successors.
    // A cached decision to skip fusion must still execute both live paths.
    mutable_words[0] = 0xf9400001;  // ldr x1, [x0]
    mutable_words[1] = 0xd65f03c0;  // ret
    writable = 0;
    old_page[0] = 5;
    rewrite.pc = mutable_code_va; rewrite.x[0] = data_va;
    assert(dispatch(mode, &rewrite) == DARWIN_UML_EVENT_SYSCALL && rewrite.x[1] == 5);
    mutable_words[1] = 0xf100143f;  // cmp x1, #5
    mutable_words[2] = 0x54000041;  // b.ne +8
    mutable_words[3] = 0x91000421;  // add x1, x1, #1
    mutable_words[4] = 0xd65f03c0;  // ret
    for (word input = 5; input <= 7; input += 2) {
        old_page[0] = input;
        rewrite.pc = mutable_code_va; rewrite.x[0] = data_va;
        assert(dispatch(mode, &rewrite) == DARWIN_UML_EVENT_SYSCALL &&
               rewrite.x[1] == (input == 5 ? 6 : 7));
    }
    for (unsigned trial = 0; trial < 32; ++trial) {
        Registers r = {0};
        r.sp = 0x80000; r.lr = stop;
        r.pc = (word)hs_increment; r.x[0] = trial;
        assert(dispatch(mode, &r) == DARWIN_UML_EVENT_SYSCALL && r.x[0] == hs_increment(trial));
        cross_exec = 0; r.pc = (word)hs_cross; r.x[0] = trial;
        assert(dispatch(mode, &r) == DARWIN_UML_EVENT_FAULT && r.pc == (word)hs_cross + 4 &&
               r.fault.address == r.pc && r.x[0] == trial + 11);
        cross_exec = 1;
        assert(dispatch(mode, &r) == DARWIN_UML_EVENT_SYSCALL && r.x[0] == hs_cross(trial));
        cross_exec = 0;
        r.pc = (word)hs_branch_boundary; r.x[0] = 0; r.lr = stop;
        assert(dispatch(mode, &r) == DARWIN_UML_EVENT_SYSCALL && r.x[0] == hs_branch_boundary(0));
        r.pc = (word)hs_branch_boundary; r.x[0] = trial + 1;
        assert(dispatch(mode, &r) == DARWIN_UML_EVENT_FAULT && r.pc == (word)hs_branch_boundary + 4 &&
               r.fault.address == r.pc && r.x[0] == trial + 1);
        cross_exec = 1;
        assert(dispatch(mode, &r) == DARWIN_UML_EVENT_SYSCALL && r.x[0] == hs_branch_boundary(trial + 1));
        r.pc = (word)hs_fp; r.x[0] = trial;
        assert(dispatch(mode, &r) == DARWIN_UML_EVENT_SYSCALL && r.x[0] == 2 * trial &&
               r.x[0] == hs_fp(trial));
        old_page[0] = ((word)(trial & 1) << 47) | ((word)(trial & 2) << 30) | (trial & 4);
        writable = 0;
        r.pc = (word)hs_load_branches; r.x[0] = data_va; r.lr = stop;
        word expected_bits = (old_page[0] & 0xffffffffU ? 1 : 0) + (!old_page[0] ? 2 : 0)
                           + ((old_page[0] >> 47) & 1) * 4 + (old_page[0] & (1UL << 31) ? 0 : 8);
        assert(hs_load_branches(old_page) == expected_bits);
        assert(dispatch(mode, &r) == DARWIN_UML_EVENT_SYSCALL && r.x[0] == expected_bits);
        unsigned char split[8] = {12, 34, 56, 78, 1, 3, 5, (unsigned char)trial};
        writable = next_readable = 0;
        memcpy((char *)old_page + 4092, split, 4);
        memcpy(next_page, split + 4, 4);
        r.pc = (word)hs_split_load; r.x[0] = data_va + 4092;
        assert(dispatch(mode, &r) == DARWIN_UML_EVENT_FAULT &&
               r.pc == (word)hs_split_load && r.x[0] == data_va + 4092 &&
               r.fault.address == data_va + 4096 && !(r.fault.error_code & DARWIN_UML_FAULT_WRITE));
        next_readable = 1;
        assert(dispatch(mode, &r) == DARWIN_UML_EVENT_SYSCALL && r.x[0] == hs_split_load(split));
        /* A split post-indexed LDP must retry with the original base. */
        next_readable = 0;
        r.pc = (word)hs_split_word_pair; r.x[0] = data_va + 4092;
        r.x[1] = r.x[2] = ~0UL;
        assert(dispatch(mode, &r) == DARWIN_UML_EVENT_FAULT &&
               r.pc == (word)hs_split_word_pair + 4 && r.x[0] == data_va + 4092 &&
               r.fault.address == data_va + 4096 && !(r.fault.error_code & DARWIN_UML_FAULT_WRITE));
        next_readable = 1;
        assert(dispatch(mode, &r) == DARWIN_UML_EVENT_SYSCALL && r.x[0] == hs_split_word_pair(split));
        peer_exec = 0;
        r.pc = (word)hs_bounce; r.x[0] = trial; r.x[1] = (word)hs_peer; r.lr = stop;
        assert(dispatch(mode, &r) == DARWIN_UML_EVENT_FAULT && r.pc == (word)hs_peer &&
               r.fault.address == (word)hs_peer && (r.fault.error_code & DARWIN_UML_FAULT_EXECUTE));
        peer_exec = 1;
        // Retry the original indirect call after restoring execution permission.
        assert(dispatch(mode, &r) == DARWIN_UML_EVENT_SYSCALL && r.x[0] == trial + 16 * 17 &&
               r.x[0] == hs_bounce(trial, hs_peer));
        r.lr = stop;
        word pair[2] = {13, 37};
        word expected_pair = hs_pairs(pair, trial);
        old_page[0] = private_page[0] = 13; old_page[1] = private_page[1] = 37;
        r.pc = (word)hs_pairs; r.x[0] = data_va; r.x[1] = trial; writable = 0;
        assert(dispatch(mode, &r) == DARWIN_UML_EVENT_FAULT && r.pc == (word)hs_pairs + 12 &&
               (r.fault.error_code & DARWIN_UML_FAULT_WRITE) && r.fault.address == data_va);
        writable = 1;
        assert(dispatch(mode, &r) == DARWIN_UML_EVENT_SYSCALL && r.x[0] == expected_pair &&
               private_page[0] == pair[0] && private_page[1] == pair[1] &&
               old_page[0] == 13 && old_page[1] == 37);
        _Alignas(16) word stack_pair[2] = {~0UL, ~0UL};
        word expected_stack = hs_stack_bank(stack_pair + 2, trial + 9);
        assert(expected_stack == trial + 9 && stack_pair[0] == expected_stack && !stack_pair[1]);
        private_page[0] = private_page[1] = ~0UL;
        r.pc = (word)hs_stack_bank; r.x[0] = data_va + 16; r.x[1] = trial + 9; r.sp = 0x80000;
        assert(dispatch(mode, &r) == DARWIN_UML_EVENT_SYSCALL && r.sp == 0x80000 &&
               r.x[0] == expected_stack && private_page[0] == expected_stack && !private_page[1]);
        Rmw ops[] = {hs_add32, hs_or32, hs_add64, hs_or64};
        for (unsigned op = 0; op < 4; ++op) {
            word input = 0xf110000000000011UL + trial;
            word start = 0xaabbccddfffffff8UL - trial;
            word ref = start, old = ops[op](input, &ref);
            private_page[0] = start;
            writable = 1; deny_ram = trial & 1;
            r.pc = (word)ops[op]; r.x[0] = input; r.x[1] = data_va; r.lr = stop;
            r.pstate = (r.pstate & 0x0fffffffUL) | 0x90000000UL;
            r.x[15] = r.x[17] = ~0UL;
            assert(dispatch(mode, &r) == DARWIN_UML_EVENT_SYSCALL);
            assert(private_page[0] == ref && r.x[0] == old && r.x[15] == 0 &&
                   r.x[16] == (op < 2 ? (uint32_t)input : input) &&
                   r.x[17] == (op < 2 ? (uint32_t)ref : ref) && (r.pstate & 0xf0000000UL) == 0x90000000UL);
        }
        deny_ram = 0;
        if (getauxval(AT_HWCAP) & HWCAP_SHA512) {
            word reference[8];
            for (unsigned n = 0; n < 8; ++n)
                private_page[n] = reference[n] = (0x9e3779b97f4a7c15UL * (trial * 8 + n + 1)) ^ (1UL << n);
            hs_sha512(reference);
            writable = 1; r.pc = (word)hs_sha512; r.x[0] = data_va; r.lr = stop;
            assert(dispatch(mode, &r) == DARWIN_UML_EVENT_SYSCALL);
            assert(!memcmp(private_page, reference, sizeof(reference)));
        }
        for (unsigned atomic = 0; atomic <= 1; ++atomic) {
            word (*operation)(word *, word) = atomic ? hs_atomic_add : hs_load_add;
            word reference = 40;
            word expected = operation(&reference, trial);
            old_page[0] = private_page[0] = 40; writable = 0;
            r.pc = (word)operation; r.x[0] = data_va; r.x[1] = trial; r.x[2] = 123;
            assert(dispatch(mode, &r) == DARWIN_UML_EVENT_FAULT && r.fault.address == data_va &&
                   (r.fault.error_code & DARWIN_UML_FAULT_WRITE) && old_page[0] == 40);
            assert(r.pc == (word)operation + (atomic ? 4 : 12));
            if (atomic) assert(r.x[2] == 123);
            writable = 1;
            assert(dispatch(mode, &r) == DARWIN_UML_EVENT_SYSCALL && old_page[0] == 40 &&
                   private_page[0] == reference && r.x[0] == expected);
        }
    }
    // Start on a proven read-only page with no compiled counterpart.
    Registers unknown = {0};
    unknown.pc = stop; unknown.sp = 0x80000;
    assert(dispatch(mode, &unknown) == DARWIN_UML_EVENT_SYSCALL);
    if (mode == 4 && getenv("HARMOSAIL_REQUIRE_EXCLUSIVE_LOOPS")) {
        // Start with a readable shared page. Only the store may fault;
        // retrying after Linux installs the private copy must modify it once.
        Registers cow = {0};
        cow.pc = (word)hs_add64; cow.lr = stop;
        cow.x[0] = 13; cow.x[1] = data_va;
        old_page[0] = private_page[0] = 0x1234; writable = 0;
        assert(dispatch(mode, &cow) == DARWIN_UML_EVENT_FAULT);
        assert(cow.pc == (word)hs_add64 + 12 && cow.fault.address == data_va &&
               (cow.fault.error_code & DARWIN_UML_FAULT_WRITE) && old_page[0] == 0x1234);
        writable = 1;
        assert(dispatch(mode, &cow) == DARWIN_UML_EVENT_SYSCALL);
        assert(old_page[0] == 0x1234 && private_page[0] == 0x1241 && cow.x[0] == 0x1234);
    }
    word native = harmosail_aot_enters();
    harmosail_profile_batch(NULL);
    assert(mode >= 2 ? native > 0 : native == 0);
    if (mode >= 2) {
        assert(profile.values[hs_unmatched_page] && profile.values[hs_step_scalar_memory] &&
               profile.values[hs_step_atomic] && profile.values[hs_native_progress] == native);
    }
    if (mode == 4 && getenv("HARMOSAIL_REQUIRE_EXCLUSIVE_LOOPS")) {
        uint64_t (*count)(void) = dlsym(RTLD_DEFAULT, "harmosail_bench_exclusive_loops");
        assert(count && count() > 0 && count() <= 4 * 16 + 1);
        printf("checked normal-RAM loop completions=%lu\n", (word)count());
    }
    if (getenv("HARMOSAIL_SKIP_STATIC_STEP")) {
        uint64_t (*count)(void) = dlsym(RTLD_DEFAULT, "harmosail_bench_step_bypasses");
        assert(count && (count() > 0) == (mode >= 2));
        printf("static STEP bypasses=%lu\n", (word)count());
    }
    if (mode >= 2 && getenv("HARMOSAIL_RESUME_BUDGET_LOOP")) {
        extern void hs_branch_to_self(void);
        Registers spin = {0};
        Vectors fp = {0};
        word tls = 0;
        spin.sp = 0x80000; spin.pc = (word)hs_branch_to_self; spin.x[0] = 42;
        uint64_t (*count)(void) = dlsym(RTLD_DEFAULT, "harmosail_test_resumed_loops");
        assert(count);
        uint64_t before = count();
        assert(harmosail_run_blocks_stamped(&spin, &fp, &tls, harmosail_user_page, 1, harmosail_code_stamp)
               == DARWIN_UML_EVENT_INTERRUPT);
        assert(spin.pc == (word)hs_branch_to_self && spin.x[0] == 42 && count() > before);
        printf("bounded self-branch budget resumes=%lu\n", (word)(count() - before));
    }
    if (mode >= 2 && getenv("HARMOSAIL_SIGNED_PAGE_HINTS")) {
        word (*hinted)(void) = dlsym(RTLD_DEFAULT, "harmosail_test_hinted_bindings");
        assert(hinted);
        Registers jump = {0};
        jump.sp = 0x80000; jump.lr = stop;
        cross_exec = 1;
        word before = hinted();
        // A short entry is retried once every 64 visits.
        for (unsigned attempt = 0; attempt < 512 && hinted() == before; ++attempt) {
            jump.pc = (word)hs_cross; jump.x[0] = attempt;
            assert(dispatch(mode, &jump) == DARWIN_UML_EVENT_SYSCALL && jump.x[0] == attempt + 11);
        }
        assert(hinted() > before);
        cross_exec = 0;
        jump.pc = (word)hs_cross; jump.x[0] = 10;
        assert(dispatch(mode, &jump) == DARWIN_UML_EVENT_FAULT && jump.pc == (word)hs_cross + 4 &&
               jump.fault.address == jump.pc && jump.x[0] == 21);
        printf("learned page rechecked execute permission, verified=%lu\n", hinted() - before);
    }
    if (mode >= 2 && getenv("HARMOSAIL_DECODER_EXPERIMENT") &&
        !strcmp(getenv("HARMOSAIL_DECODER_EXPERIMENT"), "direct-page-gates")) {
        word (*hits)(void) = dlsym(RTLD_DEFAULT, "harmosail_test_direct_bindings");
        assert(hits);
        Registers jump = {0};
        jump.sp = 0x80000; jump.lr = stop;
        cross_exec = 1;
        word before = hits();
        for (unsigned attempt = 0; attempt < 512 && hits() == before; ++attempt) {
            jump.pc = (word)hs_cross; jump.x[0] = attempt;
            assert(dispatch(mode, &jump) == DARWIN_UML_EVENT_SYSCALL && jump.x[0] == attempt + 11);
        }
        assert(hits() > before);
        before = hits();
        cross_exec = 0; jump.pc = (word)hs_cross; jump.x[0] = 3;
        assert(dispatch(mode, &jump) == DARWIN_UML_EVENT_FAULT && jump.pc == (word)hs_cross + 4 &&
               jump.fault.address == jump.pc && jump.x[0] == 14 && hits() == before);
        for (word input = 7; input <= 8; ++input) {
            jump.pc = (word)hs_direct_state; jump.x[0] = input; jump.lr = stop;
            assert(dispatch(mode, &jump) == DARWIN_UML_EVENT_SYSCALL &&
                   jump.x[0] == hs_direct_state(input) && jump.x[0] == (input == 7 ? 14 : 8));
        }
        assert(hits() > before);
        // A valid, signed executable page from a different ELF now occupies
        // the branch target. Execute its actual bytes in the ordinary path.
        replace_state_page = 1;
        before = hits();
        for (unsigned attempt = 0; attempt < 70; ++attempt) {
            jump.pc = (word)hs_direct_state; jump.x[0] = attempt; jump.lr = stop;
            assert(dispatch(mode, &jump) == DARWIN_UML_EVENT_SYSCALL &&
                   jump.x[0] == hs_peer(attempt) && hits() == before);
        }
        replace_state_page = 0;
        printf("direct page bindings=%lu; GPR, SIMD, flags, execute revocation and remapping verified\n", before);
    }
    word stalled = harmosail_aot_test_stalled_steps();
    printf("mode=%d same_pc_uncharged_steps=%lu\n", mode, stalled);
    word resolved = harmosail_aot_test_resolved_targets();
    assert((resolved > 0) == (mode >= 2 && getenv("HARMOSAIL_RESOLVE_TARGETS") != NULL));
    printf("mode=%d newly_verified_cross_targets=%lu\n", mode, resolved);
    word chained = harmosail_aot_test_cross_hits();
    assert(mode >= 2 ? chained > 0 : chained == 0);
    printf("mode=%d verified_cross_library_jumps=%lu\n", mode, chained);
    if (mode == 3) assert(!profile.values[hs_cache_reuse]);
    printf("mode=%d page_miss=%llu scalar_STEP=%llu atomic_STEP=%llu stamp_hits=%llu\n",
           mode, profile.values[hs_unmatched_page], profile.values[hs_step_scalar_memory],
           profile.values[hs_step_atomic], profile.values[hs_cache_reuse]);
    printf("mode=%d trials=32 native_progress=%lu native_reference=pass\n", mode, native);
    const char *experiment = getenv("HARMOSAIL_DECODER_EXPERIMENT");
    if (mode == 0 && experiment &&
        (!strcmp(experiment, "shipping-load-chains") || !strcmp(experiment, "grouped-loads")))
        check_load_chains(!strcmp(experiment, "shipping-load-chains"));
    if (mode == 0 && getenv("HARMOSAIL_DECODER_EXPERIMENT") &&
        !strcmp(getenv("HARMOSAIL_DECODER_EXPERIMENT"), "shipping-stack-pairs")) check_stack_pairs();
}
