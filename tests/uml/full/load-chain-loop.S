// SPDX-License-Identifier: GPL-2.0-only
.text
.balign 4096
.global hs_load_chain_loop
.type hs_load_chain_loop,%function
hs_load_chain_loop:
1:  ldr x0, [x0]
    ldr x0, [x0]
    subs x1, x1, #1
    b.ne 1b
    ret
.size hs_load_chain_loop, .-hs_load_chain_loop
.section .note.GNU-stack,"",%progbits
