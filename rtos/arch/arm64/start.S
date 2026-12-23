/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
.section .text.boot
.global _start

_start:
    ldr     x0, =__bss_start
    ldr     x1, =__bss_end
2:  cmp     x0, x1
    b.hs    3f
    str     xzr, [x0], #8
    b       2b
3:  ldr     x0, =__user_bss_start
    ldr     x1, =__user_bss_end
4:  cmp     x0, x1
    b.hs    5f
    str     xzr, [x0], #8
    b       4b
5:  ldr     x0, =__stack_top
    mov     sp, x0
    ldr     x0, =guest_vectors
    msr     vbar_el1, x0
    isb
    b       guest_main
