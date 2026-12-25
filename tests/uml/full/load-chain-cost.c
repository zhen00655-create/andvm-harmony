// SPDX-License-Identifier: GPL-2.0-only
#include "dispatch.h"
#include "uml_darwin_bridge.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { page_bytes = 4096, pages = 8192, words = page_bytes / sizeof(uintptr_t), stop_va = 0x99000 };
static _Alignas(4096) uintptr_t data[pages * words];
static _Alignas(4096) uint32_t stop_code[1024] = { 0xd4000001 }; // svc #0
static uint32_t order[2 * pages], shuffled[pages];
static unsigned long read_walks;
extern uintptr_t hs_load_chain_loop(uintptr_t, unsigned long);

void *harmosail_user_page(unsigned long va, int access)
{
    if (access == 2 && va / page_bytes == (uintptr_t)hs_load_chain_loop / page_bytes) return (void *)va;
    if (access == 2 && va / page_bytes == stop_va / page_bytes) return (char *)stop_code + va % page_bytes;
    if (access == 0 && va >= (uintptr_t)data && va - (uintptr_t)data < sizeof(data)) {
        ++read_walks;
        return (void *)va;
    }
    return NULL;
}
void harmosail_poll_stop(void) {}
int harmosail_enter_a32(struct darwin_uml_guest_registers *r, struct darwin_uml_guest_fp_registers *f,
                        unsigned long *tls, struct el0_dispatch *d)
{
    abort();
}
static uint64_t ns(void)
{
    struct timespec t;
    assert(clock_gettime(CLOCK_MONOTONIC, &t) == 0);
    return (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}
static void shuffle(uint32_t *indices, unsigned n)
{
    uint32_t rng = 0xf958132d;
    while (n > 1) {
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        unsigned j = rng % n;
        --n;
        uint32_t tmp = indices[n]; indices[n] = indices[j]; indices[j] = tmp;
    }
}
static unsigned make_ring(const char *shape)
{
    unsigned n = 2 * pages;
    if (!strcmp(shape, "one-page")) {
        n = page_bytes / 64;
        for (unsigned i = 0; i < n; ++i) order[i] = i * 64 / sizeof(uintptr_t);
        shuffle(order, n);
    } else {
        for (unsigned i = 0; i < pages; ++i) shuffled[i] = i;
        shuffle(shuffled, pages);
        for (unsigned i = 0; i < pages; ++i) {
            order[2*i] = shuffled[i] * words;
            order[2*i+1] = order[2*i] + words / 2;
        }
        if (!strcmp(shape, "scattered")) shuffle(order, n);
        else assert(!strcmp(shape, "same-page-pairs"));
    }
    for (unsigned i = 0; i < n; ++i) data[order[i]] = (uintptr_t)&data[order[(i+1) % n]];
    return n;
}
static uintptr_t interpreted(uintptr_t start, unsigned loops)
{
    struct darwin_uml_guest_registers r = {0};
    struct darwin_uml_guest_fp_registers f = {0};
    unsigned long tls = 0;
    r.x[0] = start; r.x[1] = loops;
    r.pc = (uintptr_t)hs_load_chain_loop; r.lr = stop_va; r.sp = 0x80000;
    int event;
    do {
        event = darwin_uml_enter_guest(&r, &f, sizeof(f), 1, &tls);
    } while (event == DARWIN_UML_EVENT_INTERRUPT);
    assert(event == DARWIN_UML_EVENT_SYSCALL && !r.x[1]);
    return r.x[0];
}
int main(int argc, char **argv)
{
    assert(argc == 4);
    unsigned n = make_ring(argv[2]), loops = (1U << 20) + 13;
    uintptr_t start = (uintptr_t)&data[order[0]];
    int native = !strcmp(argv[1], "native");
    for (unsigned pass = 0; pass < 2; ++pass) {
        read_walks = 0;
        uint64_t begin = ns();
        uintptr_t final = native ? hs_load_chain_loop(start, loops) : interpreted(start, loops);
        uint64_t elapsed = ns() - begin;
        assert(final == (uintptr_t)&data[order[(2 * loops) % n]]);
        if (pass) printf("LOAD_COST %s %s %s %u %llu %lu\n", argv[1], argv[2], argv[3],
                         2 * loops, (unsigned long long)elapsed, read_walks);
    }
}
