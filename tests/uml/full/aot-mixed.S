// SPDX-License-Identifier: GPL-2.0-only
// The native reference and all three dispatch paths use exactly these bytes.
.section .text,"ax",%progbits
.balign 4096
.global hs_increment
.type hs_increment,%function
hs_increment:
    .cfi_startproc
    hint #34   // BTI c (feature-absent guest).
    hint #25   // PACIASP, paired for the native runner reference.
    hint #29   // AUTIASP.
    add x0, x0, #7
    ret
    .cfi_endproc
.size hs_increment, .-hs_increment
// Fixed-PC signed budget exits must still reach the kernel's bounded poll.
.global hs_branch_to_self
.type hs_branch_to_self,%function
hs_branch_to_self:
    .cfi_startproc
1:  b 1b
    .cfi_endproc
.size hs_branch_to_self, .-hs_branch_to_self
// Exercise distinct high and low vector registers and overlapping inputs.
.global hs_sha512
.type hs_sha512,%function
hs_sha512:
    .cfi_startproc
    .arch_extension sha3
    ldp q0, q31, [x0]
    ldp q18, q7, [x0, #32]
    sha512h q0, q31, v18.2d
    sha512h2 q31, q0, v7.2d
    sha512su0 v18.2d, v18.2d
    sha512su1 v7.2d, v18.2d, v31.2d
    stp q0, q31, [x0]
    stp q18, q7, [x0, #32]
    ret
    .cfi_endproc
.size hs_sha512, .-hs_sha512
// The compiler-outlined helpers as shipped in the official Node ARM64 ELF.
.macro hs_rmw name, size, op
.global \name
.type \name,%function
\name:
    .cfi_startproc
    mov \size\()16, \size\()0
1:  ldxr \size\()0, [x1]
    \op \size\()17, \size\()0, \size\()16
    stxr w15, \size\()17, [x1]
    cbnz w15, 1b
    ret
    .cfi_endproc
.size \name, .-\name
.endm
hs_rmw hs_add32, w, add
hs_rmw hs_or32, w, orr
hs_rmw hs_add64, x, add
hs_rmw hs_or64, x, orr
// Load without first touching any other guest data translation.
.global hs_read_again
.type hs_read_again,%function
hs_read_again:
    .cfi_startproc
    ldr x2, [x0]
    ldr x0, [x1]
    ret
    .cfi_endproc
.size hs_read_again, .-hs_read_again
.global hs_read_word
.type hs_read_word,%function
hs_read_word:
    .cfi_startproc
    ldr x0, [x0]
    ret
    .cfi_endproc
.size hs_read_word, .-hs_read_word
.global hs_load_add
.type hs_load_add,%function
hs_load_add:
    .cfi_startproc
    add x1, x1, #2
    ldr x2, [x0]
    add x2, x2, x1
    str x2, [x0]
    mov x0, x2
    ret
    .cfi_endproc
.size hs_load_add, .-hs_load_add
.global hs_atomic_add
.type hs_atomic_add,%function
hs_atomic_add:
    .cfi_startproc
    add x1, x1, #2
    .arch_extension lse
    ldaddal x1, x2, [x0]
    mov x0, x2
    ret
    .cfi_endproc
.size hs_atomic_add, .-hs_atomic_add
.global hs_pairs
.type hs_pairs,%function
hs_pairs:
    .cfi_startproc
    ldp x2, x3, [x0]
    add x2, x2, x1
    eor x3, x3, x2
    stp x2, x3, [x0]
    fmov d0, x2
    dup v1.2d, x3
    eor v0.16b, v0.16b, v1.16b
    fmov x0, d0
    ret
    .cfi_endproc
.size hs_pairs, .-hs_pairs
.global hs_stack_bank
.type hs_stack_bank,%function
hs_stack_bank:
    .cfi_startproc
    mov x9, sp
    mov sp, x0
    stp x1, xzr, [sp, #-16]!
    ldp x2, x3, [sp], #16
    mov x4, sp
    mov sp, x9
    sub x4, x4, x0
    add x0, x2, x3
    add x0, x0, x4
    ret
    .cfi_endproc
.size hs_stack_bank, .-hs_stack_bank
.global hs_split_word_pair
.type hs_split_word_pair,%function
hs_split_word_pair:
    .cfi_startproc
    mov x3, x0
    ldp w1, w2, [x0], #8
    sub x0, x0, x3
    add x0, x0, x1
    add x0, x0, x2
    ret
    .cfi_endproc
.size hs_split_word_pair, .-hs_split_word_pair
.global hs_split_load
.type hs_split_load,%function
hs_split_load:
    .cfi_startproc
    ldr x0, [x0]
    ret
    .cfi_endproc
.size hs_split_load, .-hs_split_load
.global hs_load_branches
.type hs_load_branches,%function
hs_load_branches:
    .cfi_startproc
    mov x2, #0
    ldr x1, [x0]
    cbz w1, 1f
    add x2, x2, #1
1:  ldr x1, [x0]
    cbnz x1, 2f
    add x2, x2, #2
2:  ldr x1, [x0]
    tbz x1, #47, 3f
    add x2, x2, #4
3:  ldr w1, [x0]
    tbnz w1, #31, 4f
    add x2, x2, #8
4:  mov x0, x2
    ret
    .cfi_endproc
.size hs_load_branches, .-hs_load_branches
.global hs_fp
.type hs_fp,%function
hs_fp:
    .cfi_startproc
    scvtf d1, x0
    fadd d2, d1, d1
    fcvtzs x0, d2
    ret
    .cfi_endproc
.size hs_fp, .-hs_fp
.global hs_bounce
.type hs_bounce,%function
hs_bounce:
    .cfi_startproc
    mov x4, x30
    mov x3, #16
1:  blr x1
    subs x3, x3, #1
    b.ne 1b
    ret x4
    .cfi_endproc
.size hs_bounce, .-hs_bounce
.balign 4096
.space 4092
.global hs_cross
.type hs_cross,%function
hs_cross:
    .cfi_startproc
    add x0, x0, #11
    ret
    .cfi_endproc
.size hs_cross, .-hs_cross
.balign 4096
.space 4088
.Lsame_page_return:
    ret
.global hs_branch_boundary
.type hs_branch_boundary,%function
hs_branch_boundary:
    .cfi_startproc
    cbz x0, .Lsame_page_return
    add x0, x0, #5
    ret
    .cfi_endproc
.size hs_branch_boundary, .-hs_branch_boundary
// Enter the next page with live integer, NZCV and SIMD state.
.balign 4096
.space 4080
.global hs_direct_state
.type hs_direct_state,%function
hs_direct_state:
    .cfi_startproc
    mov x6, x0
    dup v17.2d, x0
    cmp x0, #7
    b .Ldirect_state_target
.Ldirect_state_target:
    csel x0, x6, xzr, eq
    umov x1, v17.d[1]
    add x0, x0, x1
    ret
    .cfi_endproc
.size hs_direct_state, .-hs_direct_state
.section .note.GNU-stack,"",%progbits
