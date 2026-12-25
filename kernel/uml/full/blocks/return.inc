/* SPDX-License-Identifier: GPL-2.0-or-later
 * Kernarium's 16-entry return ring. Store the stable per-vCPU publication
 * slot, as the individual source BlockLink is freed on eviction. */
.macro push_return_record pc, link
    ldr x15, [\link, #32]
    ldrb w12, [_vcpu, #UML_GADGET_CPU_RETURN_TOP]
    add x13, _vcpu, #UML_GADGET_CPU_RETURN_STACK
    add x13, x13, x12, lsl #4
    stp \pc, x15, [x13]
    add w12, w12, #1
    and w12, w12, #UML_GADGET_CPU_RETURN_MASK
    strb w12, [_vcpu, #UML_GADGET_CPU_RETURN_TOP]
.endm
