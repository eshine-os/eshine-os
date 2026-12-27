/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
/* Keep frame offsets in sync with the assertions in vcpu.h. */
#include "arch/arm64/include/percpu.h"
#include "kernel/include/exc_policy.h"
.section .text

/* Capture the interrupted guest before either C handler can clobber it. */
.macro save_guest_frame no_guest
    str     x0, [sp, #-16]!
    str     x1, [sp, #-16]!
    mrs     x1, tpidr_el2
    adrp    x0, cur_vcpus
    add     x0, x0, :lo12:cur_vcpus
    ldr     x0, [x0, x1, lsl #EL2_VCPU_PTR_SHIFT]
    /* With no current guest, retain the fatal EL2 diagnostic path. */
    cbz     x0, \no_guest
    ldr     x1, [sp], #16
    stp     x1, x2,  [x0, #8]
    stp     x3, x4,  [x0, #24]
    stp     x5, x6,  [x0, #40]
    stp     x7, x8,  [x0, #56]
    stp     x9, x10, [x0, #72]
    stp     x11, x12, [x0, #88]
    stp     x13, x14, [x0, #104]
    stp     x15, x16, [x0, #120]
    stp     x17, x18, [x0, #136]
    stp     x19, x20, [x0, #152]
    stp     x21, x22, [x0, #168]
    stp     x23, x24, [x0, #184]
    stp     x25, x26, [x0, #200]
    stp     x27, x28, [x0, #216]
    stp     x29, x30, [x0, #232]
    ldr     x1, [sp], #16
    str     x1, [x0]
    mrs     x1, sp_el1
    str     x1, [x0, #248]
    mrs     x1, sp_el0
    str     x1, [x0, #416]
    mrs     x1, tpidr_el1
    str     x1, [x0, #432]
    mrs     x1, elr_el2
    str     x1, [x0, #256]
    mrs     x1, spsr_el2
    str     x1, [x0, #264]
    /* Reset SP_EL2 because the trap handler never unwinds. */
    mrs     x1, tpidr_el2
    adrp    x9, excp_stacks
    add     x9, x9, :lo12:excp_stacks
    add     x9, x9, x1, lsl #EL2_EXCP_STACK_SHIFT
    add     x9, x9, #EL2_EXCP_STACK_SIZE
    mov     sp, x9
.endm

.global el1_serror_entry
el1_serror_entry:
    save_guest_frame .Lno_guest_a64_serror
    b       el1_serror

.global el1_trap
el1_trap:
    save_guest_frame .Lno_guest_a64_sync
    b       el1_sync

.global el1_a32_sync_entry
el1_a32_sync_entry:
    save_guest_frame .Lno_guest_a32_sync
    mov     x1, #EXC_SLOT_LOWER_A32_SYNC
    b       el1_a32_fault

.global el1_a32_irq_entry
el1_a32_irq_entry:
    save_guest_frame .Lno_guest_a32_irq
    mov     x1, #EXC_SLOT_LOWER_A32_IRQ
    b       el1_a32_fault

.global el1_a32_serror_entry
el1_a32_serror_entry:
    save_guest_frame .Lno_guest_a32_serror
    mov     x1, #EXC_SLOT_LOWER_A32_SERROR
    b       el1_a32_fault

.Lno_guest_a64_sync:
    add     sp, sp, #32
    mov     x0, #EXC_SLOT_LOWER_A64_SYNC
    b       el2_unexpected

.Lno_guest_a64_serror:
    add     sp, sp, #32
    mov     x0, #EXC_SLOT_LOWER_A64_SERROR
    b       el2_unexpected

.Lno_guest_a32_sync:
    add     sp, sp, #32
    mov     x0, #EXC_SLOT_LOWER_A32_SYNC
    b       el2_unexpected

.Lno_guest_a32_irq:
    add     sp, sp, #32
    mov     x0, #EXC_SLOT_LOWER_A32_IRQ
    b       el2_unexpected

.Lno_guest_a32_serror:
    add     sp, sp, #32
    mov     x0, #EXC_SLOT_LOWER_A32_SERROR
    b       el2_unexpected

.global trap_resume
trap_resume:
    ldr     x1, [x0, #248]
    msr     sp_el1, x1
    ldr     x1, [x0, #416]
    msr     sp_el0, x1
    ldr     x1, [x0, #432]             /* Linux keeps its per-CPU base here. */
    msr     tpidr_el1, x1
    ldr     x1, [x0, #256]
    msr     elr_el2, x1
    ldr     x1, [x0, #264]
    msr     spsr_el2, x1
    /*
     * Restore x0 last. An emulated load may have returned its result in x1.
     */
    ldr     x2, [x0, #16]
    ldp     x3, x4,  [x0, #24]
    ldp     x5, x6,  [x0, #40]
    ldp     x7, x8,  [x0, #56]
    ldp     x9, x10, [x0, #72]
    ldp     x11, x12, [x0, #88]
    ldp     x13, x14, [x0, #104]
    ldp     x15, x16, [x0, #120]
    ldp     x17, x18, [x0, #136]
    ldp     x19, x20, [x0, #152]
    ldp     x21, x22, [x0, #168]
    ldp     x23, x24, [x0, #184]
    ldp     x25, x26, [x0, #200]
    ldp     x27, x28, [x0, #216]
    ldp     x29, x30, [x0, #232]
    ldr     x1, [x0, #8]
    ldr     x0, [x0]
    eret

.global vcpu_enter_guest
vcpu_enter_guest:
    stp     x19, x20, [x0, #272]
    stp     x21, x22, [x0, #288]
    stp     x23, x24, [x0, #304]
    stp     x25, x26, [x0, #320]
    stp     x27, x28, [x0, #336]
    mov     x16, sp
    mov     x17, x30
    stp     x16, x17, [x0, #352]
    b       trap_resume

.global vcpu_return_host
vcpu_return_host:
    ldp     x19, x20, [x0, #272]
    ldp     x21, x22, [x0, #288]
    ldp     x23, x24, [x0, #304]
    ldp     x25, x26, [x0, #320]
    ldp     x27, x28, [x0, #336]
    ldp     x16, x17, [x0, #352]
    mov     sp, x16
    ret     x17
