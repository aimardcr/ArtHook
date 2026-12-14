// SPDX-License-Identifier: Apache-2.0

    .section .rodata
    .global  arthook_tramp_arm64_template
    .global  arthook_tramp_arm64_template_end
    .balign  8
arthook_tramp_arm64_template:
    .byte    0x50, 0x00, 0x00, 0x58
    .byte    0x00, 0x02, 0x1f, 0xd6
    .quad    0xdeadbeefdeadbeef
arthook_tramp_arm64_template_end:

    .section .note.GNU-stack,"",%progbits
