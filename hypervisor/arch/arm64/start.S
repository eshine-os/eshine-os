/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "platform/platform.h"
.section .text.boot
.global _start

_start:
    mrs     x0, CurrentEL
    and     x0, x0, #0xc
    cmp     x0, #0x8
    bne     1f

    /* Only the boot CPU may clear BSS. */
    mrs     x0, mpidr_el1
    ldr     x1, =0xff00ffffff
    and     x0, x0, x1
    ldr     x1, =host_mpidr
    mov     x2, #PLAT_BOOT_CPU
    ldr     x1, [x1, x2, lsl #3]
    cmp     x0, x1
    b.ne    1f
    msr     tpidr_el2, x2

    msr     daifset, #0xf

    ldr     x0, =__bss_start
    ldr     x1, =__bss_end
2:  cmp     x0, x1
    b.hs    3f
    str     xzr, [x0], #8
    b       2b
3:
    ldr     x0, =el2_vector_table
    msr     vbar_el2, x0
    isb

    msr     spsel, #1
    ldr     x0, =__stack_top
    mov     sp, x0
    mov     x29, xzr
    mov     x30, xzr

    /* Early UART polling path before EL2 Stage-1 MMU and runtime console init. */
    adrp    x0, .Learly_uart_msg
    add     x0, x0, :lo12:.Learly_uart_msg
    bl      early_uart_puts

    mov     x29, xzr
    mov     x30, xzr
    b       main
1:  wfi
    b       1b

.global secondary_entry
secondary_entry:
    /* PSCI passes the CPU number as context_id in x0. */
    mov     x9, x0
    mrs     x0, CurrentEL
    and     x0, x0, #0xc
    cmp     x0, #0x8
    bne     1b
    msr     daifset, #0xf
    cmp     x9, #PLAT_HOST_CPUS
    b.hs    1b
    cmp     x9, #PLAT_BOOT_CPU
    b.eq    1b
    ldr     x2, =PLAT_ONLINE_MASK
    lsrv    x2, x2, x9
    tbz     x2, #0, 1b
    mrs     x1, mpidr_el1
    ldr     x2, =0xff00ffffff
    and     x1, x1, x2
    ldr     x2, =host_mpidr
    ldr     x2, [x2, x9, lsl #3]
    cmp     x1, x2
    b.ne    1b
    msr     tpidr_el2, x9
    msr     spsel, #1
    ldr     x0, =secondary_stack_top
    /* Skip the boot CPU when numbering slots from the top down. */
    cmp     x9, #PLAT_BOOT_CPU
    cset    x1, hi
    sub     x1, x9, x1
    mov     x2, #PLAT_SEC_STACK_SIZE
    msub    x0, x1, x2, x0
    mov     sp, x0
    mov     x29, xzr
    mov     x30, xzr
    mov     x0, x9
    b       secondary_main

.section .rodata
.Learly_uart_msg:
    .asciz  "early: uart polling ready\n"
