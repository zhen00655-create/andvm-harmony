// SPDX-License-Identifier: GPL-2.0-only
// Exercise independent guest address spaces and changing mappings across syscalls.
#define _GNU_SOURCE
#include <signal.h>
#include <asm/hwcap.h>
#include <sys/auxv.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <ucontext.h>
#include <unistd.h>

static volatile sig_atomic_t saw_breakpoint;

static void on_breakpoint(int number, siginfo_t *info, void *opaque)
{
    ucontext_t *context = opaque;
    if (number != SIGTRAP || info->si_code != TRAP_BRKPT ||
        info->si_addr != (void *)(uintptr_t)context->uc_mcontext.pc ||
        *(const uint32_t *)info->si_addr != 0xd42000e0u)
        _exit(1);
    saw_breakpoint = 1;
    context->uc_mcontext.pc += 4;
}

// Some ARM64 libraries explicitly synchronize cache lines even when CTR_EL0
// permits the compiler's clear-cache helper to omit maintenance instructions.
static void cache_line(unsigned op, const volatile void *address)
{
    switch (op) {
    case 0: __asm__ volatile ("dc cvac, %0" :: "r"(address) : "memory"); break;
    case 1: __asm__ volatile ("dc cvau, %0" :: "r"(address) : "memory"); break;
    case 2: __asm__ volatile ("dc civac, %0" :: "r"(address) : "memory"); break;
    case 3: __asm__ volatile ("ic ivau, %0" :: "r"(address) : "memory"); break;
    }
}

static void sha_vectors(uint64_t *result, int wide)
{
    const uint64_t data[6] = {0x123456789abcdef0ULL,0xaaaabbbbccccddddULL,0xababababababababULL,
                              0x9091929394959697ULL,0x8060402011223344ULL,0x0807060504030201ULL};
    if (wide) {
        // SHA512H q0,q1,v2; H2 q1,q0,v2; SU0 v2,v1; SU1 v0,v1,v2.
        __asm__ volatile("ldp q0,q1,[%1]\n ldr q2,[%1,#32]\n"
            ".inst 0xce628020\n .inst 0xce628401\n .inst 0xcec08022\n .inst 0xce628820\n"
            "str q0,[%0]" :: "r"(result),"r"(data) : "v0","v1","v2","memory");
    } else {
        // Same register dependencies for the four SHA256 instructions.
        __asm__ volatile("ldp q0,q1,[%1]\n ldr q2,[%1,#32]\n"
            ".inst 0x5e024020\n .inst 0x5e025001\n .inst 0x5e282822\n .inst 0x5e026020\n"
            "str q0,[%0]" :: "r"(result),"r"(data) : "v0","v1","v2","memory");
    }
}
static int check_sha(void)
{
    static const uint64_t expected[2][2] = {
        {0x9eb817a43a613631ULL, 0x87b7213a5df4eda9ULL},
        {0x9d5611190b0b8769ULL, 0x5406cfda50b5f52fULL}
    };
    for (int wide = 0; wide <= 1; ++wide) {
        if (!(getauxval(AT_HWCAP) & (wide ? HWCAP_SHA512 : HWCAP_SHA2))) continue;
        uint64_t result[2];
        sha_vectors(result, wide);
        if (result[0] != expected[wide][0] || result[1] != expected[wide][1]) return 1;
    }
    return 0;
}

// A cached translation for the first page cannot cover a scalar spanning two pages.
static int check_scalar_boundary(long page)
{
    char *memory = mmap(NULL, page * 2, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (memory == MAP_FAILED) return 1;
    char *edge = memory + page - 4;
    uint64_t value = 0x123456789abcdef0ULL, result;
    __asm__ volatile ("str %1, [%2]\n\tldr %0, [%2]" : "=&r"(result) : "r"(value), "r"(edge) : "memory");
    if (result != value || mprotect(memory + page, page, PROT_READ)) return 1;
    pid_t child = fork();
    if (child < 0) return 1;
    if (!child) {
        // Prime the write translation, then reuse its page at the boundary.
        __asm__ volatile ("strb wzr, [%0]\n\tstr xzr, [%1]" :: "r"(memory), "r"(edge) : "memory");
        _exit(1);
    }
    int status;
    if (waitpid(child, &status, 0) != child || !WIFSIGNALED(status) || WTERMSIG(status) != SIGSEGV) return 1;
    __asm__ volatile ("ldr %0, [%1]" : "=r"(result) : "r"(edge) : "memory");
    return result != value || munmap(memory, page * 2);
}

int main(void)
{
    struct sigaction trap = {.sa_sigaction = on_breakpoint, .sa_flags = SA_SIGINFO};
    sigemptyset(&trap.sa_mask);
    if (sigaction(SIGTRAP, &trap, NULL)) return 1;
    __asm__ volatile ("brk #7");
    if (!saw_breakpoint) return 1;
    const long page = sysconf(_SC_PAGESIZE);
    if (page < 4096 || check_scalar_boundary(page) || check_sha()) return 1;
    volatile uint32_t *data = mmap(NULL, page, PROT_READ | PROT_WRITE,
                                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if ((void *)data == MAP_FAILED) return 1;
    // Qt and libgcc query CTR_EL0 before synchronizing code and data.
    unsigned long ctr;
    __asm__ volatile ("mrs %0, ctr_el0" : "=r"(ctr));
    if ((ctr & 15) != 4 || ((ctr >> 16) & 15) != 4 || ((ctr >> 28) & 3) != 3) return 1;
    __builtin___clear_cache((char *)data, (char *)data + page);
    for (unsigned i = 0; i < 1024; ++i) data[i] = i * 2654435761u;
    // Bionic tags heap pointers. Keep the tag in the register and translate
    // the data access at EL0; Linux separately controls tagged syscall buffers.
    volatile uint32_t *tagged = (volatile uint32_t *)((uintptr_t)data | (0x2aULL << 56));
    tagged[73] = data[73];
    if (tagged[73] != 73u * 2654435761u) return 1;
    if (prctl(PR_SET_TAGGED_ADDR_CTRL, PR_TAGGED_ADDR_ENABLE, 0L, 0L, 0L)) return 1;
    int pair[2];
    uint32_t copied;
    if (pipe(pair) || write(pair[1], (const void *)(tagged + 73), sizeof(copied)) != sizeof(copied) ||
        read(pair[0], &copied, sizeof(copied)) != sizeof(copied) || copied != data[73]) return 1;
    close(pair[0]); close(pair[1]);
    uint32_t expected = data[85];
    pid_t child = fork();
    if (child < 0) return 1;
    if (child == 0) {
        data[85] ^= 0xffffffffu;
        _exit(data[85] == (expected ^ 0xffffffffu) ? 0 : 1);
    }
    int status;
    if (waitpid(child, &status, 0) != child || status != 0 || data[85] != expected) return 1;
    if (mprotect((void *)data, page, PROT_READ) != 0 || data[85] != expected) return 1;
    for (unsigned op = 0; op < 4; ++op) {
        cache_line(op, tagged + 85);
        if (data[85] != expected) return 1;
        child = fork();
        if (child < 0) return 1;
        if (child == 0) {
            if (mprotect((void *)data, page, PROT_NONE)) _exit(1);
            cache_line(op, data + 85);
            _exit(1);
        }
        if (waitpid(child, &status, 0) != child || !WIFSIGNALED(status) ||
            WTERMSIG(status) != SIGSEGV) return 1;
    }
    if (mmap((void *)data, page, PROT_READ | PROT_WRITE,
             MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) != (void *)data || data[85] != 0)
        return 1;
    // Fetch consecutive instructions on different pages, then update the
    // second page and execute again after the guest changes its permissions.
    uint32_t *program = mmap(NULL, 2 * page, PROT_READ | PROT_WRITE,
                             MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if ((void *)program == MAP_FAILED) return 1;
    uint32_t *entry = program + page / sizeof(*program) - 1;
    entry[0] = 0x52800020; // mov w0, #1
    entry[1] = 0x11000400; // add w0, w0, #1
    entry[2] = 0xd65f03c0; // ret
    if (mprotect(program, 2 * page, PROT_READ | PROT_EXEC)) return 1;
    unsigned (*compute)(void) = (unsigned (*)(void))entry;
    if (compute() != 2) return 1;
    if (mprotect(entry + 1, page, PROT_READ | PROT_WRITE)) return 1;
    entry[1] = 0x11000800; // add w0, w0, #2
    __asm__ volatile ("dc cvau, %0\n\tdsb ish\n\tic ivau, %0\n\tdsb ish\n\tisb"
                      :: "r"(entry + 1) : "memory");
    if (mprotect(entry + 1, page, PROT_READ | PROT_EXEC) || compute() != 3) return 1;
    if (munmap(program, 2 * page)) return 1;
    uint32_t value = 1;
    for (unsigned i = 0; i < 5000000; ++i) {
        unsigned index = i & 1023;
        data[index] = data[index] + i;
        value = (value ^ data[index]) * 16777619u;
    }
    if (munmap((void *)data, page)) return 1;
    printf("user-memory %08x\n", value);
    return 0;
}
