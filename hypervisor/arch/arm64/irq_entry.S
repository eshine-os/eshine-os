/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
.section .text
.global el2_trap
el2_trap:
    stp     x29, x30, [sp, #-256]!
    stp     x0, x1,  [sp, #16]
    stp     x2, x3,  [sp, #32]
    stp     x4, x5,  [sp, #48]
    stp     x6, x7,  [sp, #64]
    stp     x8, x9,  [sp, #80]
    stp     x10, x11, [sp, #96]
    stp     x12, x13, [sp, #112]
    stp     x14, x15, [sp, #128]
    stp     x16, x17, [sp, #144]
    stp     x18, x19, [sp, #160]
    stp     x20, x21, [sp, #176]
    stp     x22, x23, [sp, #192]
    stp     x24, x25, [sp, #208]
    stp     x26, x27, [sp, #224]
    str     x28, [sp, #240]
    bl      el2_irq_host
    ldp     x0, x1,  [sp, #16]
    ldp     x2, x3,  [sp, #32]
    ldp     x4, x5,  [sp, #48]
    ldp     x6, x7,  [sp, #64]
    ldp     x8, x9,  [sp, #80]
    ldp     x10, x11, [sp, #96]
    ldp     x12, x13, [sp, #112]
    ldp     x14, x15, [sp, #128]
    ldp     x16, x17, [sp, #144]
    ldp     x18, x19, [sp, #160]
    ldp     x20, x21, [sp, #176]
    ldp     x22, x23, [sp, #192]
    ldp     x24, x25, [sp, #208]
    ldp     x26, x27, [sp, #224]
    ldr     x28, [sp, #240]
    ldp     x29, x30, [sp], #256
    eret

.global el2_trap_guest
el2_trap_guest:
    stp     x29, x30, [sp, #-256]!
    stp     x0, x1,  [sp, #16]
    stp     x2, x3,  [sp, #32]
    stp     x4, x5,  [sp, #48]
    stp     x6, x7,  [sp, #64]
    stp     x8, x9,  [sp, #80]
    stp     x10, x11, [sp, #96]
    stp     x12, x13, [sp, #112]
    stp     x14, x15, [sp, #128]
    stp     x16, x17, [sp, #144]
    stp     x18, x19, [sp, #160]
    stp     x20, x21, [sp, #176]
    stp     x22, x23, [sp, #192]
    stp     x24, x25, [sp, #208]
    stp     x26, x27, [sp, #224]
    str     x28, [sp, #240]
    bl      el2_irq_guest
    cbz     x0, 9f
    bl      preempt_save_frame
    /* Discard the handler stack before resuming through the saved frame. */
    mrs     x1, tpidr_el2
    adrp    x0, excp_stacks
    add     x0, x0, :lo12:excp_stacks
    add     x0, x0, x1, lsl #12
    add     x0, x0, #0x1000
    mov     sp, x0
    bl      vcpu_exit
9:
    ldp     x0, x1,  [sp, #16]
    ldp     x2, x3,  [sp, #32]
    ldp     x4, x5,  [sp, #48]
    ldp     x6, x7,  [sp, #64]
    ldp     x8, x9,  [sp, #80]
    ldp     x10, x11, [sp, #96]
    ldp     x12, x13, [sp, #112]
    ldp     x14, x15, [sp, #128]
    ldp     x16, x17, [sp, #144]
    ldp     x18, x19, [sp, #160]
    ldp     x20, x21, [sp, #176]
    ldp     x22, x23, [sp, #192]
    ldp     x24, x25, [sp, #208]
    ldp     x26, x27, [sp, #224]
    ldr     x28, [sp, #240]
    ldp     x29, x30, [sp], #256
    eret

.global preempt_save_frame
preempt_save_frame:
    mrs     x1, tpidr_el2
    adrp    x29, cur_vcpus
    add     x29, x29, :lo12:cur_vcpus
    ldr     x29, [x29, x1, lsl #3]
    ldp     x0, x1,  [sp]
    stp     x0, x1,  [x29, #232]
    ldp     x0, x1,  [sp, #16]
    stp     x0, x1,  [x29]
    ldp     x2, x3,  [sp, #32]
    stp     x2, x3,  [x29, #16]
    ldp     x4, x5,  [sp, #48]
    stp     x4, x5,  [x29, #32]
    ldp     x6, x7,  [sp, #64]
    stp     x6, x7,  [x29, #48]
    ldp     x8, x9,  [sp, #80]
    stp     x8, x9,  [x29, #64]
    ldp     x10, x11, [sp, #96]
    stp     x10, x11, [x29, #80]
    ldp     x12, x13, [sp, #112]
    stp     x12, x13, [x29, #96]
    ldp     x14, x15, [sp, #128]
    stp     x14, x15, [x29, #112]
    ldp     x16, x17, [sp, #144]
    stp     x16, x17, [x29, #128]
    ldp     x18, x19, [sp, #160]
    stp     x18, x19, [x29, #144]
    ldp     x20, x21, [sp, #176]
    stp     x20, x21, [x29, #160]
    ldp     x22, x23, [sp, #192]
    stp     x22, x23, [x29, #176]
    ldp     x24, x25, [sp, #208]
    stp     x24, x25, [x29, #192]
    ldp     x26, x27, [sp, #224]
    stp     x26, x27, [x29, #208]
    ldr     x0, [sp, #240]
    str     x0, [x29, #224]
    mrs     x0, sp_el1
    str     x0, [x29, #248]
    mrs     x0, sp_el0
    str     x0, [x29, #416]
    mrs     x0, tpidr_el1             /* Match el1_trap before trap_resume. */
    str     x0, [x29, #432]
    mrs     x0, elr_el2
    str     x0, [x29, #256]
    mrs     x0, spsr_el2
    str     x0, [x29, #264]
    ldr     x9, [x29, #248]
    movz    x10, #0x4018, lsl #16
    movk    x10, #0x8e00
    cmp     x9, x10
    b.lo    9f
    movz    x10, #0x4018, lsl #16
    movk    x10, #0x9180
    cmp     x9, x10
    b.hs    9f
    stp     x29, x30, [sp, #-16]!
    mov     x0, x29
    mov     x1, x9
    mov     x2, #2
    bl      hv_sp_el1_tramp_hit
    ldp     x29, x30, [sp], #16
9:
    ret
