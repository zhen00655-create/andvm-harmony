// SPDX-License-Identifier: GPL-2.0-only
// Diagnostic-only main-thread CPU timer for the fixed public ARM64 Node ELF.
// Use pread on procfs so a non-frame-pointer or a guard page ends the walk.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

static timer_t timer;
static int memfd = -1, active;
static uintptr_t low, high;
static volatile sig_atomic_t ticks, self, children, missed, truncated, bins[(SCAN_SIZE + 63) / 64];

static volatile sig_atomic_t white, identifier, keyword;

static int in_scanner(uintptr_t pc) { return pc - SCAN_START < SCAN_SIZE; }

static void sample(int sig, siginfo_t *info, void *state) {
    (void)sig;
    int saved = errno;
    mcontext_t *c = &((ucontext_t *)state)->uc_mcontext;
    uintptr_t pc = c->pc, fp = c->regs[29];
    ++ticks;
    missed += info->si_overrun;
    if (in_scanner(pc)) {
        ++self;
        ++bins[(pc - SCAN_START) / 64];
    } else {
        for (unsigned i = 0; i < 128; ++i) {
            uintptr_t frame[2];
            if ((fp & 15) || fp < low || fp > high - sizeof(frame) ||
                pread(memfd, frame, sizeof(frame), fp) != sizeof(frame)) {
                ++truncated;
                break;
            }
            uintptr_t site = frame[1] - 4;
            if (in_scanner(site)) {
                ++children;
                // These BL offsets are verified against the exact ELF at build time.
                switch (site - SCAN_START) {
                case 0x288: case 0x3c4: ++white; break;
                case 0xa58: case 0xda4: ++identifier; break;
                case 0xbb8: ++keyword; break;
                }
                break;
            }
            if (!frame[0]) break;
            if (frame[0] <= fp || i == 127) { ++truncated; break; }
            fp = frame[0];
        }
    }
    errno = saved;
}

__attribute__((constructor)) static void start(void) {
    struct stat self_exe, expected;
    if (stat("/proc/self/exe", &self_exe) || stat("/opt/node/bin/node", &expected) ||
        self_exe.st_dev != expected.st_dev || self_exe.st_ino != expected.st_ino) return;
    pthread_attr_t attr;
    void *base;
    size_t length;
    if (pthread_getattr_np(pthread_self(), &attr) || pthread_attr_getstack(&attr, &base, &length)) return;
    pthread_attr_destroy(&attr);
    low = (uintptr_t)base;
    high = low + length;
    memfd = open("/proc/self/mem", O_RDONLY | O_CLOEXEC);
    if (memfd < 0) { perror("scanner proc mem"); return; }
    int sig = SIGRTMIN + 6;
    struct sigaction previous, sa = {.sa_sigaction=sample, .sa_flags=SA_SIGINFO | SA_RESTART};
    sigemptyset(&sa.sa_mask);
    if (sigaction(sig, NULL, &previous) || previous.sa_handler != SIG_DFL || sigaction(sig, &sa, NULL)) return;
    struct sigevent evt = {.sigev_notify=SIGEV_THREAD_ID, .sigev_signo=sig};
    evt._sigev_un._tid = syscall(SYS_gettid);
    struct itimerspec interval = {{0, 13700000}, {0, 13700000}};
    if (timer_create(CLOCK_THREAD_CPUTIME_ID, &evt, &timer) || timer_settime(timer, 0, &interval, NULL)) {
        perror("scanner CPU timer");
        return;
    }
    active = 1;
}

__attribute__((destructor)) static void finish(void) {
    if (!active) return;
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGRTMIN + 6);
    pthread_sigmask(SIG_BLOCK, &set, NULL);
    timer_delete(timer);
    dprintf(2, "HS_SCAN_CPU ticks=%d self=%d children=%d overrun=%d incomplete_walks=%d\n",
            ticks, self, children, missed, truncated);
    dprintf(2, "HS_SCAN_CALLEES whitespace=%d identifier=%d keyword=%d other=%d\n",
            white, identifier, keyword, children - white - identifier - keyword);
    for (unsigned i = 0; i < sizeof(bins)/sizeof(*bins); i++)
        if (bins[i]) dprintf(2, "HS_SCAN_BIN %x %d\n", 64*i, bins[i]);
    close(memfd);
}
