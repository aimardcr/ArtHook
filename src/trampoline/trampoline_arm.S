// SPDX-License-Identifier: Apache-2.0

    .arm
    .section .rodata
    .global  arthook_tramp_arm_template
    .global  arthook_tramp_arm_template_end
    .balign  4
arthook_tramp_arm_template:
    .byte    0x00, 0xc0, 0x9f, 0xe5
    .byte    0x1c, 0xff, 0x2f, 0xe1
    .word    0xdeadbeef
arthook_tramp_arm_template_end:

    .section .note.GNU-stack,"",%progbits
