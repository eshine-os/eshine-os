/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
.text
.global _start
.type _start, %function
_start:
    ldr x0, [sp]
    add x1, sp, #8
    bl main
    mov x8, #93                 /* exit */
    svc #0
    brk #0
.size _start, . - _start
.section .note.GNU-stack,"",%progbits
