/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_EXC_POLICY_H
#define ESHINE_EXC_POLICY_H

/*
 * EL2 vector slot indices (offset = slot * 0x80 from VBAR_EL2).
 * Safe to include from both AArch64 assembly and C.
 */
#define EXC_SLOT_CUR_SP0_SYNC      0
#define EXC_SLOT_CUR_SP0_IRQ       1
#define EXC_SLOT_CUR_SP0_FIQ       2
#define EXC_SLOT_CUR_SP0_SERROR    3
#define EXC_SLOT_CUR_SPX_SYNC      4
#define EXC_SLOT_CUR_SPX_IRQ       5
#define EXC_SLOT_CUR_SPX_FIQ       6
#define EXC_SLOT_CUR_SPX_SERROR    7
#define EXC_SLOT_LOWER_A64_SYNC    8
#define EXC_SLOT_LOWER_A64_IRQ     9
#define EXC_SLOT_LOWER_A64_FIQ     10
#define EXC_SLOT_LOWER_A64_SERROR  11
#define EXC_SLOT_LOWER_A32_SYNC    12
#define EXC_SLOT_LOWER_A32_IRQ     13
#define EXC_SLOT_LOWER_A32_FIQ     14
#define EXC_SLOT_LOWER_A32_SERROR  15
#define EXC_SLOT_COUNT             16

#define EXC_SPSR_AARCH32           (1UL << 4)

#ifndef __ASSEMBLER__

#include <stdbool.h>
#include "kernel/include/err_handler.h"
#include "kernel/include/types.h"

enum exc_owner {
    EXC_OWNER_EL2 = 0,
    EXC_OWNER_GUEST = 1,
};

enum exc_disposition {
    EXC_DISP_EL2_SYNC,
    EXC_DISP_EL2_IRQ,
    EXC_DISP_EL2_FATAL,
    EXC_DISP_GUEST_SYNC,
    EXC_DISP_GUEST_IRQ,
    EXC_DISP_GUEST_SERROR,
    EXC_DISP_GUEST_FAULT_UNSUP,
};

struct exc_slot_policy {
    const char *name;
    enum exc_owner owner;
    enum exc_disposition disp;
    enum err_class fault_class;
    bool has_esr;
    bool has_far;
};

/*
 * Architecture-wide AArch64-only execution policy (Arm DDI 0487 D1.10.2):
 * - EL2/EL1/EL0 AArch64: supported (EL1 enforced by HCR_EL2.RW=1)
 * - EL1 AArch32: unsupported (prevented by HCR_EL2.RW=1)
 * - EL0 AArch32: unsupported even when ID_AA64PFR0_EL1.EL0 == 2
 *
 * The entire architecture does not support AArch32 at any privilege level.
 * When HCR_EL2.RW=1, exceptions from AArch32 EL0 enter via Lower-EL AArch64
 * slots (0x400/0x480/0x580) with SPSR_EL2.M[4] == 1 and fail closed as
 * ERR_UNSUPPORTED_EXEC. Slots 0x600/0x680/0x780 remain wired for containment.
 */
static inline bool exc_lower_el_supported(u32 el, bool aarch64)
{
    return (el == 0U || el == 1U) && aarch64;
}

static inline bool exc_spsr_is_aarch32(u64 spsr)
{
    return (spsr & EXC_SPSR_AARCH32) != 0UL;
}

static inline struct exc_slot_policy exc_slot_policy_get(u32 slot,
                                                         bool has_cur_vcpu)
{
    static const struct exc_slot_policy table[EXC_SLOT_COUNT] = {
        [EXC_SLOT_CUR_SP0_SYNC] = {
            "cur-el2-sp0-sync", EXC_OWNER_EL2, EXC_DISP_EL2_SYNC,
            ERR_INTERNAL, true, true,
        },
        [EXC_SLOT_CUR_SP0_IRQ] = {
            "cur-el2-sp0-irq", EXC_OWNER_EL2, EXC_DISP_EL2_FATAL,
            ERR_INTERNAL, false, false,
        },
        [EXC_SLOT_CUR_SP0_FIQ] = {
            "cur-el2-sp0-fiq", EXC_OWNER_EL2, EXC_DISP_EL2_FATAL,
            ERR_INTERNAL, false, false,
        },
        [EXC_SLOT_CUR_SP0_SERROR] = {
            "cur-el2-sp0-serror", EXC_OWNER_EL2, EXC_DISP_EL2_FATAL,
            ERR_INTERNAL, true, false,
        },
        [EXC_SLOT_CUR_SPX_SYNC] = {
            "cur-el2-spx-sync", EXC_OWNER_EL2, EXC_DISP_EL2_SYNC,
            ERR_INTERNAL, true, true,
        },
        [EXC_SLOT_CUR_SPX_IRQ] = {
            "cur-el2-spx-irq", EXC_OWNER_EL2, EXC_DISP_EL2_IRQ,
            ERR_INTERNAL, false, false,
        },
        [EXC_SLOT_CUR_SPX_FIQ] = {
            "cur-el2-spx-fiq", EXC_OWNER_EL2, EXC_DISP_EL2_FATAL,
            ERR_INTERNAL, false, false,
        },
        [EXC_SLOT_CUR_SPX_SERROR] = {
            "cur-el2-spx-serror", EXC_OWNER_EL2, EXC_DISP_EL2_FATAL,
            ERR_INTERNAL, true, false,
        },
        [EXC_SLOT_LOWER_A64_SYNC] = {
            "lower-aarch64-sync", EXC_OWNER_GUEST, EXC_DISP_GUEST_SYNC,
            ERR_INTERNAL, true, true,
        },
        [EXC_SLOT_LOWER_A64_IRQ] = {
            "lower-aarch64-irq", EXC_OWNER_GUEST, EXC_DISP_GUEST_IRQ,
            ERR_INTERNAL, false, false,
        },
        /* HCR_EL2.FMO == 0: physical FIQ is unconfigured and unattributable. */
        [EXC_SLOT_LOWER_A64_FIQ] = {
            "lower-aarch64-fiq", EXC_OWNER_EL2, EXC_DISP_EL2_FATAL,
            ERR_INTERNAL, false, false,
        },
        [EXC_SLOT_LOWER_A64_SERROR] = {
            "lower-aarch64-serror", EXC_OWNER_GUEST, EXC_DISP_GUEST_SERROR,
            ERR_SERROR, true, false,
        },
        [EXC_SLOT_LOWER_A32_SYNC] = {
            "lower-aarch32-sync", EXC_OWNER_GUEST, EXC_DISP_GUEST_FAULT_UNSUP,
            ERR_UNSUPPORTED_EXEC, true, true,
        },
        /* Hardware does not update ESR_EL2/FAR_EL2/HPFAR_EL2 on IRQ. */
        [EXC_SLOT_LOWER_A32_IRQ] = {
            "lower-aarch32-irq", EXC_OWNER_GUEST, EXC_DISP_GUEST_FAULT_UNSUP,
            ERR_UNSUPPORTED_EXEC, false, false,
        },
        /* HCR_EL2.FMO == 0: physical FIQ is unconfigured and unattributable. */
        [EXC_SLOT_LOWER_A32_FIQ] = {
            "lower-aarch32-fiq", EXC_OWNER_EL2, EXC_DISP_EL2_FATAL,
            ERR_INTERNAL, false, false,
        },
        [EXC_SLOT_LOWER_A32_SERROR] = {
            "lower-aarch32-serror", EXC_OWNER_GUEST, EXC_DISP_GUEST_FAULT_UNSUP,
            ERR_UNSUPPORTED_EXEC, true, false,
        },
    };
    struct exc_slot_policy entry;

    if (slot >= EXC_SLOT_COUNT) {
        entry.name = "unknown-slot";
        entry.owner = EXC_OWNER_EL2;
        entry.disp = EXC_DISP_EL2_FATAL;
        entry.fault_class = ERR_INTERNAL;
        entry.has_esr = false;
        entry.has_far = false;
        return entry;
    }

    entry = table[slot];
    if (entry.owner == EXC_OWNER_GUEST && !has_cur_vcpu) {
        entry.owner = EXC_OWNER_EL2;
        entry.disp = EXC_DISP_EL2_FATAL;
        entry.fault_class = ERR_INTERNAL;
    }
    return entry;
}

static inline const char *exc_slot_name(u32 slot)
{
    return exc_slot_policy_get(slot, true).name;
}

#endif /* __ASSEMBLER__ */

#endif /* ESHINE_EXC_POLICY_H */
