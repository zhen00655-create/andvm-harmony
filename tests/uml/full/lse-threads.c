/* SPDX-License-Identifier: GPL-2.0-only */
#include <asm/hwcap.h>
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/auxv.h>

static uint64_t total;
static void *increment(void *unused)
{
    for (unsigned i = 0; i < 8192; ++i) {
        uint64_t old, one = 1;
        __asm__ volatile("ldaddal %x[in], %x[out], [%[p]]"
                         : [out] "=&r" (old) : [in] "r" (one), [p] "r" (&total) : "memory");
    }
    return NULL;
}

int main(void)
{
    unsigned lse = !!(getauxval(AT_HWCAP) & HWCAP_ATOMICS);
    printf("HS_LSE_CAP %u\n", lse);
    if (!lse) return 0;
    pthread_t threads[4];
    for (unsigned i = 0; i < 4; ++i) assert(!pthread_create(&threads[i], NULL, increment, NULL));
    for (unsigned i = 0; i < 4; ++i) assert(!pthread_join(threads[i], NULL));
    assert(total == 32768);
    /* Compare pairs must update the expected value even after a failed CAS. */
    _Alignas(16) unsigned __int128 memory = ((unsigned __int128)7 << 64) | 9;
    unsigned __int128 expected = memory, replacement = ((unsigned __int128)13 << 64) | 15;
    assert(__atomic_compare_exchange_n(&memory, &expected, replacement, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
    assert(!__atomic_compare_exchange_n(&memory, &expected, 0, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
    assert(expected == replacement && memory == replacement);
    puts("HS_LSE_RESULT 32768 pair-cas-ok");
}
