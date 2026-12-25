// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct el0_dispatch;
struct darwin_uml_guest_registers;
struct darwin_uml_guest_fp_registers;

void *harmosail_el0_page(struct el0_dispatch *, uint64_t, int);
int harmosail_enter_a32(struct darwin_uml_guest_registers *, struct darwin_uml_guest_fp_registers *,
                     unsigned long *, struct el0_dispatch *);

#ifdef __cplusplus
}
#endif
