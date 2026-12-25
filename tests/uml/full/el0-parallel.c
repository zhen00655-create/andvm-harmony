// SPDX-License-Identifier: GPL-2.0-only
#include "uml_darwin_bridge.h"
#include "dispatch.h"
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <unistd.h>

enum { code_va = 0x1000, data_va = 0x2000 };
struct mapping {
    _Alignas(16) uint32_t code[1024];
    _Alignas(16) uint64_t data[512];
    unsigned lane;
};
static _Thread_local struct mapping *current;
static pthread_barrier_t fetch_barrier;

void *harmosail_user_page(unsigned long va, int access) {
    if ((va & ~4095UL) == code_va && access == 2) {
        // Force both carriers into the decoder before either may execute.
        pthread_barrier_wait(&fetch_barrier);
        return (unsigned char *)current->code + (va & 4095);
    }
    if ((va & ~4095UL) == data_va && access == 1)
        return (unsigned char *)current->data + (va & 4095);
    return NULL;
}
void harmosail_poll_stop(void) {}
int harmosail_enter_a32(struct darwin_uml_guest_registers *r, struct darwin_uml_guest_fp_registers *f, unsigned long *tls, struct el0_dispatch *dispatch) {
    abort();
}
static void *run(void *arg) {
    current = arg;
    const unsigned bias = current->lane + 1;
    current->code[0] = 0x91000000u | (bias << 10); // ADD X0, X0, #bias
    current->code[1] = 0xf9000020u;                // STR X0, [X1]
    struct darwin_uml_guest_fp_registers fp = {0};
    unsigned long tls = 0x12345600ul + bias;
    for (unsigned i = 0; i < 4096; ++i) {
        struct darwin_uml_guest_registers regs = {0};
        uint64_t initial = ((uint64_t)bias << 40) | i;
        bool breakpoint = (i + current->lane) % 2;
        current->code[2] = breakpoint ? 0xd4200000u : 0xd4000001u; // BRK #0 or SVC #0
        const int expected_event = breakpoint ? DARWIN_UML_EVENT_BREAKPOINT : DARWIN_UML_EVENT_SYSCALL;
        const unsigned long expected_pc = code_va + (breakpoint ? 8 : 12);
        regs.pc = code_va;
        regs.x[0] = initial;
        regs.x[1] = data_va;
        int event = darwin_uml_enter_guest(&regs, &fp, sizeof(fp), i, &tls);
        if (event != expected_event || regs.pc != expected_pc ||
            (breakpoint && regs.fault.address != expected_pc) ||
            regs.x[0] != initial + bias || current->data[0] != initial + bias ||
            tls != 0x12345600ul + bias) {
            fprintf(stderr,"lane %u round %u event %d pc %lx reg %lx data %lx\n",bias,i,event,
                    (unsigned long)regs.pc,(unsigned long)regs.x[0],(unsigned long)current->data[0]);
            exit(1);
        }
    }
    return NULL;
}
int main(void) {
    struct mapping lanes[2] = { {.lane=0}, {.lane=1} };
    pthread_t workers[2];
    if (pthread_barrier_init(&fetch_barrier,NULL,2)) return 1;
    alarm(15);
    for (unsigned i=0; i<2; ++i) if (pthread_create(&workers[i],NULL,run,&lanes[i])) return 1;
    for (unsigned i=0; i<2; ++i) if (pthread_join(workers[i],NULL)) return 1;
    alarm(0);
    pthread_barrier_destroy(&fetch_barrier);
    puts("Two native carriers retired 8192 independent EL0 syscall and breakpoint dispatches at identical guest addresses");
}
