// SPDX-License-Identifier: GPL-2.0-only
/* Test-only outer entry counts actual EL0 syscall returns from all ARM64
 * execution engines. No syscall arguments, guest pointers or data are read. */
#include <stdint.h>
#include "uml_darwin_bridge.h"
static uint64_t counts[513];
int harmosail_measured_guest(void *, void *, unsigned long, unsigned long, unsigned long *);
int darwin_uml_enter_guest(void *gp, void *fp, unsigned long size, unsigned long gen, unsigned long *tls)
{
    int reason = harmosail_measured_guest(gp, fp, size, gen, tls);
    if (reason == DARWIN_UML_EVENT_SYSCALL) {
        const struct darwin_uml_guest_registers *r = gp;
        if (!(r->pstate & 0x10)) {
            unsigned long nr = r->x[8];
            __atomic_fetch_add(&counts[nr < 512 ? nr : 512], 1, __ATOMIC_RELAXED);
        }
    }
    return reason;
}
__attribute__((visibility("default"))) uint64_t harmosail_count_syscall(unsigned nr)
{
    return nr < 513 ? __atomic_load_n(&counts[nr], __ATOMIC_RELAXED) : 0;
}
