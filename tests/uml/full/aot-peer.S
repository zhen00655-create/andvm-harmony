// SPDX-License-Identifier: GPL-2.0-only
.text
.balign 4096
.global hs_peer
.type hs_peer,%function
hs_peer:
    .cfi_startproc
    add x0, x0, #17
    ret
    .cfi_endproc
.size hs_peer, .-hs_peer
.section .note.GNU-stack,"",%progbits
