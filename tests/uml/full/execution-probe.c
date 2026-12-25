// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <assert.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

static volatile uint32_t links[4096];

static uint64_t nanos(void)
{
    struct timespec stamp;
    assert(!clock_gettime(CLOCK_MONOTONIC, &stamp));
    return (uint64_t)stamp.tv_sec * 1000000000 + stamp.tv_nsec;
}

int main(void)
{
    int pid = getpid();
    for (unsigned n = 0; n < 4096; ++n) links[n] = (n * 5 + 1) & 4095;
    uint64_t word = 0x12345678, a = nanos();
    for (unsigned n = 0; n < 8000000; ++n) {
        word ^= word >> 11;
        word = (word << 13 | word >> 51) + 0x9e3779b9;
    }
    uint64_t b = nanos();
    unsigned cursor = 17;
    for (unsigned n = 0; n < 8000003; ++n) cursor = links[cursor];
    // Each system call must actually enter the kernel.
    uint64_t c = nanos();
    for (unsigned n = 0; n < 32768; ++n) assert(syscall(SYS_getpid) == pid);
    uint64_t d = nanos();
    printf("HS_PROBE %d %016" PRIx64 " %u %" PRIu64 " %" PRIu64 " %" PRIu64 "\n",
           pid, word, cursor, b-a, c-b, d-c);
    return 0;
}
