// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <dlfcn.h>
#include <stdbool.h>
#include <stdint.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "phase-profile.h"

static unsigned starts, stops;
static int start(const char *name) {
    assert(strcmp(name, starts ? "help.cpu" : "install.cpu") == 0);
    ++starts;
    return 1;
}
static void stop(void) { ++stops; }
static uint64_t hashes(void) { return (starts + stops) * 11; }
static void check(void) { assert(starts == 2 && stops == 2); }

int main(void)
{
    phase_start = start;
    phase_stop = stop;
    phase_hashes = hashes;
    assert(atexit(check) == 0);
    assert(capture_serial());
    fputs("ignore this longer console line before the first marker\nHS_PHASE_", stdout);
    fputs("INSTALL\r\nHS_PHASE_HELP\n", stderr);
    fputs("HS_PHASE_DONE\n", stdout);
    return 0;
}
