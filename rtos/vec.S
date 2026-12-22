/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
/*
 * All switch paths use a 272-byte frame. ELR and SPSR precede x0, an
 * eight-byte pad and x1 through x30. ELR selects the resume point.
 */
.macro VENTRY target
    .align 7
    b       \target
.endm

.section .vectors, "ax"
.align 11
.global guest_vectors
guest_vectors:
    /* Current EL, SP_EL0 */
    VENTRY guest_sync_sp0
    VENTRY guest_irq_sp0
    VENTRY guest_park
    VENTRY guest_park
    /* Current EL, SP_ELx */
    VENTRY guest_sync
    VENTRY guest_irq
    VENTRY guest_park
    VENTRY guest_park
    /* Lower EL, AArch64 */
    VENTRY guest_el0_sync
    VENTRY guest_el0_irq
    VENTRY guest_park
    VENTRY guest_park
    VENTRY guest_park
    VENTRY guest_park
    VENTRY guest_park
    VENTRY guest_park

guest_park:
    wfi
    nop
    b       guest_park

.macro RT_PUSH_GPRS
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
.endm

.macro RT_POP_GPRS keep_x9_x10=0
    ldr     x0,  [sp], #16
    ldp     x1,  x2,  [sp], #16
    ldp     x3,  x4,  [sp], #16
    ldp     x5,  x6,  [sp], #16
    ldp     x7,  x8,  [sp], #16
    .if \keep_x9_x10
    add     sp, sp, #16
    .else
    ldp     x9,  x10, [sp], #16
    .endif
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
.endm

.equ RT_FPEN_MASK, 0x300000
.macro RT_SWITCH_BOOKKEEP
    mrs     x9, tpidr_el1
    ldr     x1, =rt_cur_arr
    ldr     x2, [x1, x9, lsl #3]
    mov     x3, sp
    ldr     x11, [x2, #RT_KSTK_OFF]
    cbz     x11, 9f
    sub     x12, x11, #4096
    cmp     x3, x12
    adr     x4, 9f
    b.lo    .Lbk_viol
    cmp     x3, x11
    b.hs    .Lbk_viol
9:  str     x3, [x2]
    /* Preserve the user TLS pointer across task switches. */
    mrs     x3, tpidr_el0
    str     x3, [x2, #736]
    ldr     x1, =rt_fp_owner_arr
    ldr     x10, [x1, x9, lsl #3]
    ldr     x1, =rt_fp_stat_arr
    ldr     w12, [x1, x9, lsl #2]
    add     w12, w12, #1
    str     w12, [x1, x9, lsl #2]
    mrs     x12, cpacr_el1
    cmp     x0, x10
    b.eq    1f
    bic     x12, x12, #RT_FPEN_MASK
    msr     cpacr_el1, x12
    b       2f
1:  orr     x12, x12, #RT_FPEN_MASK
    msr     cpacr_el1, x12
2:
    ldr     x1, =rt_cur_arr
    str     x0, [x1, x9, lsl #3]
    ldr     x3, [x0]
    ldr     x11, [x0, #RT_KSTK_OFF]
    cbz     x11, 7f
    sub     x12, x11, #4096
    cmp     x3, x12
    adr     x4, 7f
    b.lo    .Lbk_viol_arm
    cmp     x3, x11
    b.hs    .Lbk_viol_arm
7:  mov     sp, x3
    ldr     x3, [x0, #736]
    msr     tpidr_el0, x3
    /*
     * A zero TTBR selects the kernel page table. User translations carry the
     * process ASID across switches.
     */
    ldr     x3, [x0, #696]
    cbnz    x3, 3f
    ldr     x1, =rt_mm0_l0
    ldr     x3, [x1]
3:
    msr     ttbr0_el1, x3
    isb
.endm

.Lbk_viol_arm:
    mov     x2, x0
    b       .Lbk_viol

.Lbk_viol_usp:
    mov     x3, x5
    mov     x2, x0
    b       .Lbk_viol

.Lbk_viol_elr:
    mov     x2, x0
    mov     x3, x5
    ldr     x11, [x0, #RT_KSTK_OFF]
    b       .Lbk_viol

.Lbk_viol_elr_ret:
    mov     x3, x0
    ldr     x2, =rt_cur_arr
    mrs     x9, tpidr_el1
    ldr     x2, [x2, x9, lsl #3]
    ldr     x11, [x2, #RT_KSTK_OFF]
    mov     x0, x2
    b       .Lbk_viol

.Lbk_x30_coop:
    mov     x3, x30
    mov     x7, sp
    ldr     x5, [sp, #-8]
    ldr     x6, [sp, #-16]
    ldr     x10, =rt_x30_probe
    str     x5, [x10]
    str     x6, [x10, #8]
    str     x7, [x10, #16]
    ldr     x2, =rt_cur_arr
    mrs     x9, tpidr_el1
    ldr     x2, [x2, x9, lsl #3]
    ldr     x11, [x2, #RT_KSTK_OFF]
    b       .Lbk_viol

.Lbk_x30_consume:
    mov     x3, x30
    ldr     x2, =rt_cur_arr
    mrs     x9, tpidr_el1
    ldr     x2, [x2, x9, lsl #3]
    ldr     x11, [x2, #RT_KSTK_OFF]
    b       .Lbk_viol

.Lbk_viol:
    mov     x9, x4
    mrs     x8, spsel
    msr     spsel, #1
    mov     x7, sp
    msr     spsel, #0
    mov     x10, sp
    msr     spsel, x8
    mrs     x5, spsr_el1
    mov     x6, x0
    mov     x1, x3
    mov     x0, x2
    mrs     x4, elr_el1
    mov     x3, x9
    mov     x2, x11
    ldr     x12, =__stack_top
    mov     sp, x12
    stp     x10, x8, [sp, #-16]!
    bl      rt_bookkeep_violation

guest_irq_sp0:
    msr     spsel, #0
    b       guest_irq

guest_irq:
    RT_PUSH_GPRS
    mrs     x9, spsel
    cbz     x9, 4f
    mov     x10, sp
    ldr     x11, =rt_el0_tramp
    sub     x12, x11, #512
    cmp     x10, x12
    b.lo    4f
    add     x12, x11, #576
    cmp     x10, x12
    b.hs    4f
    mrs     x9, tpidr_el1
    ldr     x2, =rt_cur_arr
    ldr     x2, [x2, x9, lsl #3]
    ldr     x11, [x2, #RT_KSTK_OFF]
    mov     x3, x10
    adr     x4, 4f
    b       .Lbk_viol
4:
    mrs     x0, elr_el1
    mrs     x1, spsr_el1
    stp     x0, x1, [sp, #-16]!
    bl      rt_irq_dispatch
    cbz     x0, .Lpop_same
    RT_SWITCH_BOOKKEEP
    b       .Lpop
.Lpop_same:
    add     sp, sp, #16
    b       .Lregs
.Lpop:
    ldp     x5, x6, [sp], #16
    movz    x11, #0x4000, lsl #16
    cmp     x5, x11
    adr     x4, 16f
    b.lo    .Lbk_viol_elr
    movz    x12, #0x8000, lsl #16
    cmp     x5, x12
    b.hs    .Lbk_viol_elr
16:
    msr     elr_el1, x5
    msr     spsr_el1, x6
    tst     x6, #0xc
    bne     .Lel1
    ldr     x5, [x0, #672]
    movz    x11, #0x4020, lsl #16
    cmp     x5, x11
    adr     x4, 6f
    b.lo    .Lbk_viol_usp
    movz    x12, #0x8000, lsl #16
    cmp     x5, x12
    b.hs    .Lbk_viol_usp
6:
    mrs     x6, tpidr_el1
    ldr     x7, =rt_el0_tramp
    add     x7, x7, x6, lsl #5
    add     x7, x7, #32
#ifdef RT_TRACE_RETURN
    mrs     x9, tpidr_el1
    ldr     x10, =rt_el0_tramp
    add     x10, x10, x9, lsl #5
    add     x10, x10, #32
    cmp     x7, x10
    b.eq    13f
    mov     x3, x7
    ldr     x2, =rt_cur_arr
    ldr     x2, [x2, x9, lsl #3]
    ldr     x11, [x2, #RT_KSTK_OFF]
    adr     x4, 13f
    b       .Lbk_viol
#endif
13:
.Lrestore_el0:
    /*
     * x5 = user SP, x7 = this CPU's exception stack top. Keep the saved
     * x9/x10 on that stack until both SP banks are installed. All entry paths
     * reach this tail with exceptions masked.
     */
    ldp     x9, x10, [sp, #80]
    stp     x9, x10, [x7, #-16]
    mov     x9, x5
    mov     x10, x7
    RT_POP_GPRS keep_x9_x10=1
    msr     spsel, #0
    mov     sp, x9
    msr     spsel, #1
    mov     sp, x10
    ldp     x9, x10, [sp, #-16]
    eret
.Lel1:
    mrs     x5, spsel
    cbnz    x5, .Lel1_t
    /* Pop the frame on the target stack so SP_EL1 advances past it. */
    mov     x5, sp
    ldr     x9, =rt_el0_tramp
    sub     x10, x9, #512
    cmp     x5, x10
    b.lo    15f
    add     x10, x9, #576
    cmp     x5, x10
    b.hs    15f
    mov     x3, x5
    ldr     x11, [x0, #RT_KSTK_OFF]
    adr     x4, 15f
    b       .Lbk_viol_arm
15:
    /* EL1t resumes on SP_EL0. Restore its pre-exception value before eret. */
    tst     x6, #1
    bne     .Lel1_swap
    add     x6, x5, #256
    mov     sp, x6
    msr     spsel, #1
    mov     sp, x5
    b       .Lregs
.Lel1_swap:
    msr     spsel, #1
    mov     sp, x5
    b       .Lregs
.Lel1_t:
    tst     x6, #1
    bne     .Lregs
    add     x6, sp, #256
    msr     spsel, #0
    mov     sp, x6
    msr     spsel, #1
.Lregs:
#ifdef RT_TRACE_RETURN
    mrs     x12, elr_el1
    mrs     x13, spsr_el1
    mrs     x14, tpidr_el1
    mov     x15, sp
    ldr     x16, =rt_resume_ring
    ldr     x17, =rt_resume_ring_idx
    ldr     w18, [x17]
    add     w19, w18, #1
    str     w19, [x17]
    and     w18, w18, #63
    add     x16, x16, x18, lsl #5
    str     x15, [x16]
    str     x12, [x16, #8]
    str     x13, [x16, #16]
    str     x14, [x16, #24]
#endif
    RT_POP_GPRS
    eret

guest_sync_sp0:
    msr     spsel, #0
guest_sync:
    RT_PUSH_GPRS
    mrs     x0, elr_el1
    mrs     x1, spsr_el1
    stp     x0, x1, [sp, #-16]!
    bl      rt_sync_fault
    ldp     xzr, x1, [sp], #16
    msr     spsr_el1, x1
    b       .Lregs

.pushsection .text
.global rt_copy_from_user
rt_copy_from_user:
    cbz     x2, 2f
1:  ldtrb   w3, [x1]
    strb    w3, [x0], #1
    add     x1, x1, #1
    subs    x2, x2, #1
    b.ne    1b
2:  mov     x0, #0
    ret
.pushsection .ex_table, "a", %progbits
    .balign 8
    .quad   1b, .Lcopy_efault
.popsection

.global rt_copy_to_user
rt_copy_to_user:
    cbz     x2, 3f
1:  ldrb    w3, [x1], #1
2:  sttrb   w3, [x0]
    add     x0, x0, #1
    subs    x2, x2, #1
    b.ne    1b
3:  mov     x0, #0
    ret
.Lcopy_efault:
    mov     x0, #-14
    ret
.pushsection .ex_table, "a", %progbits
    .balign 8
    .quad   2b, .Lcopy_efault
.popsection

/* Naturally aligned futex and TID words use one user access each. */
.global rt_load_user_u32
rt_load_user_u32:
1:  ldtr    w2, [x1]
    str     w2, [x0]
    mov     x0, #0
    ret
.pushsection .ex_table, "a", %progbits
    .balign 8
    .quad   1b, .Lcopy_efault
.popsection

/* A robust-list link is read as one aligned pointer. */
.global rt_load_user_u64
rt_load_user_u64:
1:  ldtr    x2, [x1]
    str     x2, [x0]
    mov     x0, #0
    ret
.pushsection .ex_table, "a", %progbits
    .balign 8
    .quad   1b, .Lcopy_efault
.popsection

.global rt_store_user_u32
rt_store_user_u32:
1:  sttr    w1, [x0]
    mov     x0, #0
    ret
.pushsection .ex_table, "a", %progbits
    .balign 8
    .quad   1b, .Lcopy_efault
.popsection
.popsection

.equ RT_USTK_OFF, 672
.equ RT_KSTK_OFF, 680

.macro RT_EL0_ENTER
    stp     x9, x10, [sp, #-16]!
    str     x11, [sp, #-16]!
    mrs     x9, tpidr_el1
    ldr     x10, =rt_cur_arr
    ldr     x10, [x10, x9, lsl #3]
    msr     spsel, #0
    mov     x11, sp
    str     x11, [x10, #RT_USTK_OFF]
    ldr     x11, [x10, #RT_KSTK_OFF]
    mov     sp, x11
    RT_PUSH_GPRS
    mrs     x0, elr_el1
    mrs     x1, spsr_el1
    stp     x0, x1, [sp, #-16]!
    /* Recover the user registers saved on the trampoline. */
    mrs     x9, tpidr_el1
    ldr     x10, =rt_el0_tramp
    add     x10, x10, x9, lsl #5
    ldr     x11, [x10, #16]
    str     x11, [sp, #96]
    ldr     x11, [x10, #24]
    str     x11, [sp, #104]
    ldr     x11, [x10, #0]
    str     x11, [sp, #112]
    add     x11, x10, #32
    msr     spsel, #1
    mov     sp, x11
#ifdef RT_TRACE_RETURN
    mrs     x9, tpidr_el1
    ldr     x10, =rt_el0_tramp
    add     x10, x10, x9, lsl #5
    add     x10, x10, #32
    cmp     x11, x10
    b.eq    12f
    mov     x3, x11
    ldr     x2, =rt_cur_arr
    ldr     x2, [x2, x9, lsl #3]
    ldr     x11, [x2, #RT_KSTK_OFF]
    adr     x4, 12f
    b       .Lbk_viol
#endif
12:
    msr     spsel, #0
.endm

.macro RT_EL0_RET
    /*
     * Mask interrupts until eret so a nested IRQ cannot save a partially
     * restored frame.
     */
    msr     daifset, #0xf
    ldp     x0, x1, [sp], #16
    movz    x11, #0x4000, lsl #16
    cmp     x0, x11
    adr     x4, 68f
    b.lo    .Lbk_viol_elr_ret
    movz    x12, #0x8000, lsl #16
    cmp     x0, x12
    b.hs    .Lbk_viol_elr_ret
68:
    msr     elr_el1, x0
    msr     spsr_el1, x1
    mrs     x0, tpidr_el1
    ldr     x1, =rt_el0_tramp
    add     x1, x1, x0, lsl #5
    add     x1, x1, #32
    mrs     x9, tpidr_el1
#ifdef RT_TRACE_RETURN
    ldr     x10, =rt_el0_tramp
    add     x10, x10, x9, lsl #5
    add     x10, x10, #32
    cmp     x1, x10
    b.eq    14f
    mov     x3, x1
    ldr     x2, =rt_cur_arr
    ldr     x2, [x2, x9, lsl #3]
    ldr     x11, [x2, #RT_KSTK_OFF]
    adr     x4, 14f
    b       .Lbk_viol
#endif
14:
    ldr     x10, =rt_cur_arr
    ldr     x10, [x10, x9, lsl #3]
    ldr     x5, [x10, #RT_USTK_OFF]
    mov     x7, x1
    b       .Lrestore_el0
.endm

guest_el0_sync:
    RT_EL0_ENTER
    mrs     x0, esr_el1
    lsr     x0, x0, #26
    cmp     x0, #0x15
    b.ne    1f
    /* Blocking syscalls need timer interrupts to wake the caller. */
    msr     daifclr, #0xf
    mov     x0, sp
    bl      rt_syscall_dispatch
    RT_EL0_RET
1:  mov     x0, sp
    bl      rt_el0_fault

    RT_EL0_RET

guest_el0_irq:
    RT_EL0_ENTER
    bl      rt_irq_dispatch
    cbz     x0, .Lel0_same
    RT_SWITCH_BOOKKEEP
    b       .Lpop
.Lel0_same:
    RT_EL0_RET

.global rt_frame_init_el0
/* x0 to x4 hold task, kernel SP, user SP, entry and argument. */
rt_frame_init_el0:
    sub     x1, x1, #272
    str     x3, [x1, #0]
    str     xzr, [x1, #8]
    str     x4, [x1, #16]
    str     x1, [x0]
    str     x2, [x0, #RT_USTK_OFF]
    add     x1, x1, #272
    str     x1, [x0, #RT_KSTK_OFF]
    ret

.global rt_switch_to
rt_switch_to:
    /*
     * Keep IRQs masked while changing the current task and restoring its
     * frame.
     */
    stp     x12, x13, [sp, #-16]!
    ldr     x12, =0xa5a5a5a5a5a5a5a5
    cmp     x30, x12
    adr     x4, 66f
    b.eq    .Lbk_x30_coop
    ldp     x12, x13, [sp], #16
66:
    RT_PUSH_GPRS
    /* Recover the caller's DAIF from the saved x1 slot. */
    ldr     x1, [sp, #16]
    and     x1, x1, #0x3c0
    mov     x3, #5
    orr     x1, x1, x3
    msr     daifset, #0xf
    adr     x2, .Lcoop_ret
    stp     x2, x1, [sp, #-16]!
    ldr     x0, [sp, #16]
    RT_SWITCH_BOOKKEEP
    b       .Lpop
.Lcoop_ret:
    stp     x12, x13, [sp, #-16]!
    ldr     x12, =0xa5a5a5a5a5a5a5a5
    cmp     x30, x12
    adr     x4, 67f
    b.eq    .Lbk_x30_consume
    ldp     x12, x13, [sp], #16
    ret
67:

.global rt_frame_init
/* x0 to x3 hold task, stack top, entry and argument. */
rt_frame_init:
    sub     x1, x1, #272
    adr     x4, rt_trampoline
    str     x4, [x1, #0]
    mov     x4, #5
    str     x4, [x1, #8]
    str     x3, [x1, #16]
    str     x2, [x1, #32]
    str     x1, [x0]
    add     x1, x1, #272
    str     x1, [x0, #RT_KSTK_OFF]
    ret

rt_trampoline:
    blr     x1
    b       rt_task_exit

.global rtos_secondary_entry
rtos_secondary_entry:
    msr     daifset, #0xf
    msr     tpidr_el1, x0
    ldr     x1, =guest_vectors      /* VBAR_EL1 is local to this CPU. */
    msr     vbar_el1, x1
    isb
    ldr     x1, =__cpu1_stack_top
    mov     sp, x1
    b       rtos_secondary_main
