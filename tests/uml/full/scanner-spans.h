// SPDX-License-Identifier: GPL-2.0-only
#include <stdio.h>
#include <string.h>
#include "scanner-image.h"

// A span starts on entry from outside the function or on re-entering pd_run.
// Sample spans rather than individual instructions so short runs are eligible.
struct ScanSpan {
    unsigned inside, measured, first, last, handlers;
    unsigned zone, zone_handlers, count;
    struct { unsigned zone, handlers; u64 elapsed; } parts[16];
    u64 start, page, since;
};
static inline u64 scan_ticks(void) {
    u64 t;
    __asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(t) :: "memory");
    return t;
}
// A 64-byte region may contain several basic blocks. Time each visit at its
// actual boundaries, including repeated visits, then log after stopping the
// span clock. Bound the scratch on the UML carrier stack.
static void scan_zone(struct ScanSpan *s, u64 now) {
    if (s->count < sizeof(s->parts) / sizeof(*s->parts)) {
        s->parts[s->count].zone = s->zone;
        s->parts[s->count].handlers = s->zone_handlers;
        s->parts[s->count++].elapsed = now - s->since;
    }
}
static void scan_finish(struct ScanSpan *s) {
    if (s->measured) {
        u64 now = scan_ticks(), elapsed = now - s->start, hz;
        scan_zone(s, now);
        __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(hz));
        fprintf(stderr, "\nHS_SCAN %u %u %u %llu %llu\n", s->first, s->last, s->handlers,
                (unsigned long long)elapsed, (unsigned long long)hz);
        for (unsigned i = 0; i < s->count; ++i)
            fprintf(stderr, "\nHS_SCAN_ZONE %u %u %llu\n", s->parts[i].zone,
                    s->parts[i].handlers, (unsigned long long)s->parts[i].elapsed);
    }
    s->inside = s->measured = 0;
}
static inline void scan_visit(struct ScanSpan *s, u64 pc, const u8 *bytes) {
    if (pc - SCAN_START >= SCAN_SIZE) {
        if (s->inside) scan_finish(s);
        return;
    }
    unsigned offset = pc - SCAN_START;
    u64 page = pc & ~4095ULL;
    if (!s->inside) {
        static _Thread_local unsigned remaining = 127, rng = 0xdc137f;
        s->inside = 1;
        if (--remaining) return;
        rng = rng * 1664525U + 1013904223U;
        remaining = 64 + (rng >> 25);
        if (memcmp(bytes, scan_pages + (page - (SCAN_START & ~4095ULL)), 4096)) return;
        s->measured = 1;
        s->first = offset;
        s->handlers = 0;
        s->page = page;
        s->zone = offset & ~63U;
        s->count = s->zone_handlers = 0;
        s->since = s->start = scan_ticks();
    }
    if (s->measured) {
        if (page != s->page) {
            if (memcmp(bytes, scan_pages + (page - (SCAN_START & ~4095ULL)), 4096)) {
                s->measured = 0;
                return;
            }
            s->page = page;
        }
        unsigned zone = offset & ~63U;
        if (zone != s->zone) {
            u64 now = scan_ticks();
            scan_zone(s, now);
            s->since = now;
            s->zone = zone;
            s->zone_handlers = 0;
        }
        s->zone_handlers++;
        s->handlers++;
        s->last = offset;
    }
}
