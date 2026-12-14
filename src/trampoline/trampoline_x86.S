// SPDX-License-Identifier: Apache-2.0

    .section .rodata
    .global  arthook_tramp_x86_template
    .global  arthook_tramp_x86_template_end
    .balign  4
arthook_tramp_x86_template:
    .byte    0x68
    .long    0xdeadbeef
    .byte    0xc3
arthook_tramp_x86_template_end:

    .section .note.GNU-stack,"",%progbits
