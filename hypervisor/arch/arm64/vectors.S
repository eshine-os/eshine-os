/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "kernel/include/exc_policy.h"

.macro VENTRY target
    .align 7
    b       \target
.endm

.macro VUNEXP slot
    .align 7
    mov     x0, #\slot
    b       el2_unexpected
.endm

.section .vectors, "ax"
.align 11
.global el2_vector_table
el2_vector_table:
    /* Current EL, SP_EL0 */
    VENTRY el2_sync
    VUNEXP EXC_SLOT_CUR_SP0_IRQ
    VUNEXP EXC_SLOT_CUR_SP0_FIQ
    VUNEXP EXC_SLOT_CUR_SP0_SERROR
    /* Current EL, SP_ELx */
    VENTRY el2_sync
    VENTRY el2_trap
    VUNEXP EXC_SLOT_CUR_SPX_FIQ
    VUNEXP EXC_SLOT_CUR_SPX_SERROR
    /* Lower EL, AArch64 */
    VENTRY el1_trap
    VENTRY el2_trap_guest
    VUNEXP EXC_SLOT_LOWER_A64_FIQ
    VENTRY el1_serror_entry
    /* Lower EL, AArch32 */
    VENTRY el1_a32_sync_entry
    VENTRY el1_a32_irq_entry
    VUNEXP EXC_SLOT_LOWER_A32_FIQ
    VENTRY el1_a32_serror_entry
