/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
.macro VENTRY target
    .align 7
    b       \target
.endm

.section .vectors, "ax"
.align 11
.global el2_vector_table
el2_vector_table:
    /* Current EL, SP_EL0 */
    VENTRY el2_sync
    VENTRY el2_trap
    VENTRY el2_unexpected
    VENTRY el2_unexpected
    /* Current EL, SP_ELx */
    VENTRY el2_sync
    VENTRY el2_trap
    VENTRY el2_unexpected
    VENTRY el2_unexpected
    /* Lower EL, AArch64 */
    VENTRY el1_trap
    VENTRY el2_trap_guest
    VENTRY el2_unexpected
    VENTRY el1_serror_entry
    /* Lower EL, AArch32 */
    VENTRY el2_unexpected
    VENTRY el2_unexpected
    VENTRY el2_unexpected
    VENTRY el2_unexpected
