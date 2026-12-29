/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
.macro VENTRY target
    .align 7
    .ifc \target,guest_park
    mov     x0, #((. - guest_vectors) / 128)
    .endif
    b       \target
.endm

.section .vectors, "ax"
.align 11
.global guest_vectors
guest_vectors:
    /* Current EL, SP_EL0 */
    VENTRY guest_park
    VENTRY guest_irq
    VENTRY guest_park
    VENTRY guest_park
    /* Current EL, SP_ELx */
    VENTRY guest_park
    VENTRY guest_irq
    VENTRY guest_park
    VENTRY guest_park
    /* Unexpected lower EL exceptions, including optional fault probes. */
    VENTRY guest_park
    VENTRY guest_park
    VENTRY guest_park
    VENTRY guest_park
    VENTRY guest_park
    VENTRY guest_park
    VENTRY guest_park
    VENTRY guest_park

guest_park:
    msr     daifset, #0xf
    mrs     x1, esr_el1
    mrs     x2, elr_el1
    mrs     x3, far_el1
    mrs     x4, spsr_el1
    b       guest_exception

guest_irq:
    stp     x29, x30, [sp, #-16]!
    stp     x27, x28, [sp, #-16]!
    stp     x25, x26, [sp, #-16]!
    stp     x23, x24, [sp, #-16]!
    stp     x21, x22, [sp, #-16]!
    stp     x19, x20, [sp, #-16]!
    stp     x17, x18, [sp, #-16]!
    stp     x15, x16, [sp, #-16]!
    stp     x13, x14, [sp, #-16]!
    stp     x11, x12, [sp, #-16]!
    stp     x9,  x10, [sp, #-16]!
    stp     x7,  x8,  [sp, #-16]!
    stp     x5,  x6,  [sp, #-16]!
    stp     x3,  x4,  [sp, #-16]!
    stp     x1,  x2,  [sp, #-16]!
    str     x0,  [sp, #-16]!
    mrs     x1,  elr_el1
    mrs     x2,  spsr_el1
    stp     x1,  x2,  [sp, #-16]!
    bl      guest_irq_c
    msr     daifset, #2
    ldp     x1,  x2,  [sp], #16
    msr     elr_el1,  x1
    msr     spsr_el1, x2
    ldr     x0,  [sp], #16
    ldp     x1,  x2,  [sp], #16
    ldp     x3,  x4,  [sp], #16
    ldp     x5,  x6,  [sp], #16
    ldp     x7,  x8,  [sp], #16
    ldp     x9,  x10, [sp], #16
    ldp     x11, x12, [sp], #16
    ldp     x13, x14, [sp], #16
    ldp     x15, x16, [sp], #16
    ldp     x17, x18, [sp], #16
    ldp     x19, x20, [sp], #16
    ldp     x21, x22, [sp], #16
    ldp     x23, x24, [sp], #16
    ldp     x25, x26, [sp], #16
    ldp     x27, x28, [sp], #16
    ldp     x29, x30, [sp], #16
    eret

.section .text
.balign 4
.global guest_a32_sync_gadget
guest_a32_sync_gadget:
    .word   0xe5900000  /* ldr r0, [r0] (unmapped Stage-2 IPA -> A32 sync) */
    .word   0xeafffffe  /* b . */

.global guest_a32_irq_gadget
guest_a32_irq_gadget:
    .word   0xeafffffe  /* b . (awaits next host IRQ -> A32 irq) */
