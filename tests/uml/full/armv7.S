/* SPDX-License-Identifier: GPL-2.0-only */
/* Check ARM-to-Thumb interworking, VFP, optional CRC32C and Linux EABI. */
.syntax unified
.fpu vfpv3
.arm
.global _start
_start:
    mov r0, #7
    mov r1, #6
    blx multiply
    mov r4, r0
    /* Find AT_HWCAP2 after argv and envp in Linux's initial stack. */
    ldr r0, [sp]
    add r1, sp, #8
    add r1, r1, r0, lsl #2
1:  ldr r0, [r1], #4
    cmp r0, #0
    bne 1b
2:  ldmia r1!, {r2, r3}
    cmp r2, #0
    beq 3f
    cmp r2, #26
    bne 2b
    tst r3, #16
    blxne check_crc
3:
    mov r0, #1
    adr r1, message
    adr r2, message_end
    sub r2, r2, r1
    mov r7, #4
    svc #0
    mov r0, r4
    mov r7, #1
    svc #0
message:
    .ascii "harmosail-armv7\n"
message_end:
.balign 4
.thumb
.thumb_func
multiply:
    vmov s0, r0
    vmov s1, r1
    vcvt.f32.s32 s0, s0
    vcvt.f32.s32 s1, s1
    vmul.f32 s0, s0, s1
    vcvt.s32.f32 s0, s0
    vmov r0, s0
    bx lr
.arch armv8-a
.arch_extension crc
.thumb_func
check_crc:
    movs r2, #0
    ldr r0, =0x12345678
    crc32cw r3, r2, r0
    ldr r0, =0xfa745634
    cmp r3, r0
    it ne
    movne r4, #1
    bx lr
.section .note.GNU-stack,"",%progbits
