// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/ptrace.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <ucontext.h>
#include <unistd.h>

extern const char aligned_target[], after_step[];
static volatile sig_atomic_t alignment_seen;

static void on_alignment(int number, siginfo_t *info, void *opaque)
{
    ucontext_t *context = opaque;
    uintptr_t target = (uintptr_t)aligned_target + 1;
    if (number != SIGBUS || info->si_code != BUS_ADRALN ||
        (uintptr_t)info->si_addr != target || context->uc_mcontext.pc != target)
        _exit(1);
    alignment_seen = 1;
    context->uc_mcontext.pc = (uintptr_t)aligned_target;
}

static _Noreturn void child_step(void)
{
    if (ptrace(PTRACE_TRACEME, 0, NULL, NULL)) _exit(1);
    register long pid __asm__("x0") = getpid();
    register long signal_number __asm__("x1") = SIGSTOP;
    register long syscall_number __asm__("x8") = SYS_kill;
    // The parent resumes this child at the first NOP. Only that NOP may retire.
    __asm__ volatile ("svc #0\n\tnop\n\t.global after_step\n\tafter_step:\n\tnop"
                      : "+r"(pid) : "r"(signal_number), "r"(syscall_number) : "memory", "cc");
    _exit(pid != 0);
}

int main(void)
{
    struct sigaction action = {.sa_sigaction = on_alignment, .sa_flags = SA_SIGINFO};
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGBUS, &action, NULL)) return 1;
    __asm__ volatile ("adr x9, aligned_target\n\tadd x9, x9, #1\n\tbr x9\n\t.global aligned_target\n\taligned_target:\n\tnop"
                      ::: "x9", "memory");
    if (!alignment_seen) return 1;

    pid_t child = fork();
    if (child < 0) return 1;
    if (child == 0) child_step();
    int status;
    siginfo_t info;
    for (unsigned step = 0; step < 2; ++step) {
        if (waitpid(child, &status, 0) != child || !WIFSTOPPED(status)) return 1;
        int ok = step == 0 ? WSTOPSIG(status) == SIGSTOP :
            WSTOPSIG(status) == SIGTRAP && !ptrace(PTRACE_GETSIGINFO, child, NULL, &info) &&
            info.si_code == TRAP_TRACE && (uintptr_t)info.si_addr == (uintptr_t)after_step;
        if (!ok || ptrace(step == 0 ? PTRACE_SINGLESTEP : PTRACE_CONT, child, NULL, NULL)) {
            kill(child, SIGKILL);
            waitpid(child, &status, 0);
            return 1;
        }
    }
    if (waitpid(child, &status, 0) != child || !WIFEXITED(status) || WEXITSTATUS(status)) return 1;
    puts("ARM64 received BUS_ADRALN and stepped one NOP with TRAP_TRACE");
    return 0;
}
