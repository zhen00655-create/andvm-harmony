/* SPDX-License-Identifier: GPL-2.0-or-later
 * x9 is the per-vCPU site, x10 the live BR/BLR/RET target. Every hit still
 * checks the full guest PC and the publication epoch in harmosail_follow_slot.
 * No hint carries a pointer into an evictable translated block. Guest NZCV
 * stays live across these gadgets, including the training path. */
.macro follow_indirect_link ras=0
    ldp x11, x8, [x9]
    eor x11, x11, x10
    cbnz x11, Lhs_second\@
    cbnz x8, Lhs_follow\@
Lhs_second\@:
    ldp x11, x8, [x9, #16]
    eor x11, x11, x10
    cbnz x11, Lhs_predict\@
    cbnz x8, Lhs_follow\@
Lhs_predict\@:
    .if \ras
    ldrb w12, [_vcpu, #UML_GADGET_CPU_RETURN_TOP]
    sub w12, w12, #1
    and w12, w12, #UML_GADGET_CPU_RETURN_MASK
    add x13, _vcpu, #UML_GADGET_CPU_RETURN_STACK
    add x13, x13, x12, lsl #4
    ldp x11, x8, [x13]
    eor x11, x11, x10
    cbnz x11, Lhs_table\@
    cbz x8, Lhs_table\@
    strb w12, [_vcpu, #UML_GADGET_CPU_RETURN_TOP]
    b Lhs_train\@
    .endif
Lhs_table\@:
    lsr x11, x10, #2
    eor x11, x11, x10, lsr #18
    eor x11, x11, x10, lsr #34
    uxth w11, w11
    ldr x8, [_vcpu, #UML_GADGET_CPU_TARGET_TIER]
    add x8, x8, x11, lsl #5
Lhs_train\@:
    ldrb w12, [x9, #32]
    add x13, x9, x12, lsl #4
    stp x10, x8, [x13]
    eor w12, w12, #1
    strb w12, [x9, #32]
Lhs_follow\@:
    mov x9, x10
    harmosail_follow_slot
.endm
