/* SPDX-License-Identifier: GPL-2.0-or-later
 * The source owns an immutable guest target and a pointer to a stable cache
 * slot. Only a slot validated for this Linux entry may supply native words.
 * Keep NZCV intact; the guest can take a branch between flag consumers. */
.macro harmosail_follow_slot
    ldp x10, x11, [x8]
    eor x10, x10, x9
    cbnz x10, Lharmosail_link_miss\@
    ldr x10, [_vcpu, #UML_ARM64_CPU_CODE_SEQUENCE_SEEN]
    eor x11, x11, x10
    cbnz x11, Lharmosail_link_miss\@
    ldp x8, _stream, [x8, #16]
    ldurb w11, [_stream, #UML_GADGET_LINK_HEADER_COUNT]
    add x29, x29, x11
    tbz x29, #63, Lharmosail_link_miss\@
    br x8
Lharmosail_link_miss\@:
    str x9, [_vcpu, #UML_GADGET_CPU_PC]
    mov w0, wzr
    b uml_arm64_gadget_leave
.endm


// On entry x9 is the expected guest PC and x8 is its publication slot.
.macro follow_block_link link
    ldr x9, [\link]
    ldr x8, [\link, #32]
    harmosail_follow_slot
.endm

/* Linked FP blocks use the same stream/header layout as integer blocks.
 * Back up one word for Kernarium's lazy FP loader to enter the first gadget. */
.pushsection .text.harmosail_fp_entry,"ax",@progbits
.hidden harmosail_block_fp_entry
.globl harmosail_block_fp_entry
.p2align 2
harmosail_block_fp_entry:
    sub _stream, _stream, #8
    b uml_arm64_gadget_fp_link_entry
.popsection
