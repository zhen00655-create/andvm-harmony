/* SPDX-License-Identifier: GPL-2.0-only */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "cpu/arm64/layout/assembly_offsets.h"

extern const unsigned char blob[];
struct test_case { unsigned pc, page, target; uint64_t (*reference)(uint64_t); };
#include "cases.h"
struct target { const void *native, *instance; };
static struct target no_target(const void *table, uint64_t address)
{
    (void)table;
    (void)address;
    return (struct target){0};
}
struct callbacks {
    void *refill;
    struct target (*lookup)(const void *, uint64_t);
    void *mops;
};
struct result { uint64_t reason, retired; };
typedef struct result (*entry_fn)(void *, void *, uint64_t, const void *, uint64_t,
                                   const struct callbacks *, const uint8_t *);

int main(void)
{
    static const struct callbacks callbacks = { .lookup = no_target };
    const uint64_t sentinel = 0x400000000ULL;
    const entry_fn enter = (entry_fn)(blob + ENTER_OFFSET);
    for (size_t i = 0; i < sizeof(cases)/sizeof(cases[0]); ++i) {
        const struct test_case *test = &cases[i];
        for (unsigned trial = 0; trial < 3; ++trial) {
            _Alignas(16) uint64_t state[256] = {0};
            static uint8_t pages[PAGES];
            for (unsigned j = 0; j < 31; ++j)
                state[j] = 0xcdef123456789abcULL ^ (trial * 11 + j);
            state[30] = sentinel;
            state[UML_GADGET_CPU_SP / 8] = 0x12345000;
            state[UML_GADGET_CPU_PC / 8] = test->pc;
            state[UML_GADGET_CPU_NZCV / 8] = 0xa0000000;
            uint64_t before[34];
            memcpy(before, state, sizeof(before));
            memset(pages, 0, sizeof(pages));
            pages[test->page] = 1;
            struct result result = enter(state, NULL, 0, blob + test->target, 128, &callbacks, pages);
            if (result.reason != 1 || !result.retired || state[0] != test->reference(before[0]) ||
                state[UML_GADGET_CPU_PC / 8] != sentinel ||
                state[UML_GADGET_CPU_NZCV / 8] != before[UML_GADGET_CPU_NZCV / 8] ||
                memcmp(state + 1, before + 1, 31 * sizeof(uint64_t)))
                return EXIT_FAILURE;
        }
    }
    return EXIT_SUCCESS;
}
