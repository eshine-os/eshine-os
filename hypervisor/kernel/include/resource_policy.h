/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_RESOURCE_POLICY_H
#define ESHINE_RESOURCE_POLICY_H

#include <stdbool.h>
#include <stddef.h>
#include "kernel/include/types.h"

/*
 * Architectural EL2 trap controls when HCR_EL2.E2H == 0 (Arm DDI 0487).
 *
 * CPTR_EL2:
 *   RES1 bits: [13:12], [9], [7:0] = 0x32FF (bit 12 is TSM when FEAT_SME exists).
 *   TZ    (bit 8):  trap SVE accesses to EL2 (RES1 if FEAT_SVE is absent).
 *   TFP   (bit 10): 0 allows FP/SIMD, context-switched per vCPU.
 *   TTA   (bit 20): trap Trace system register accesses to EL2.
 *   TCPAC (bit 31): 0 allows EL1 CPACR_EL1, saved/restored per vCPU.
 */
#define CPTR_EL2_RES1   0x32FFUL
#define CPTR_EL2_TZ     (1UL << 8)
#define CPTR_EL2_TFP    (1UL << 10)
#define CPTR_EL2_TTA    (1UL << 20)
#define CPTR_EL2_TCPAC  (1UL << 31)
#define CPTR_EL2_GUEST  (CPTR_EL2_RES1 | CPTR_EL2_TZ | CPTR_EL2_TTA)

/*
 * MDCR_EL2:
 *   HPMN  [4:0]: 0 leaves zero programmable guest PMU event counters.
 *   TPMCR (bit 5): trap PMCR_EL0 accesses.
 *   TPM   (bit 6): trap PMU register accesses.
 *   TDA   (bit 9): trap debug register accesses (MDSCR_EL1 virtualized per vCPU).
 */
#define MDCR_EL2_HPMN_MASK 0x1FUL
#define MDCR_EL2_TPMCR     (1UL << 5)
#define MDCR_EL2_TPM       (1UL << 6)
#define MDCR_EL2_TDA       (1UL << 9)

/*
 * Gate 50 compatibility: keep TPM=0/TPMCR=0 so PMCR_EL0 ID remains readable
 * (inert on TCG with HPMN=0). Enabling MDCR_EL2_GUEST_STRICT_PMU is an opt-in
 * compatibility change that traps PMU accesses to the RAZ/WI handler in
 * exceptions.c and affects Gate 50's dbg demo assertion.
 */
#define MDCR_EL2_GUEST            MDCR_EL2_TDA
#define MDCR_EL2_GUEST_STRICT_PMU (MDCR_EL2_TDA | MDCR_EL2_TPM | MDCR_EL2_TPMCR)

enum res_ext_id {
    RES_EXT_FPSIMD = 0,
    RES_EXT_DEBUG,
    RES_EXT_PMU,
    RES_EXT_SVE,
    RES_EXT_TRACE,
    RES_EXT_COUNT,
};

enum res_ext_policy {
    RES_POLICY_SUPPORTED_CTXSW = 0,
    RES_POLICY_VIRTUALIZED,
    RES_POLICY_UNTRAPPED_INERT,
    RES_POLICY_DISABLED_TRAPPED,
};

struct res_ext_desc {
    enum res_ext_id id;
    const char *name;
    enum res_ext_policy policy;
    u64 cptr_mask;
    u64 mdcr_mask;
    bool scrub_on_retire;
};

static inline const struct res_ext_desc *res_ext_policy_of(enum res_ext_id id)
{
    static const struct res_ext_desc table[RES_EXT_COUNT] = {
        [RES_EXT_FPSIMD] = {
            .id = RES_EXT_FPSIMD,
            .name = "fpsimd",
            .policy = RES_POLICY_SUPPORTED_CTXSW,
            .cptr_mask = 0UL,
            .mdcr_mask = 0UL,
            .scrub_on_retire = true,
        },
        [RES_EXT_DEBUG] = {
            .id = RES_EXT_DEBUG,
            .name = "debug",
            .policy = RES_POLICY_VIRTUALIZED,
            .cptr_mask = 0UL,
            .mdcr_mask = MDCR_EL2_TDA,
            .scrub_on_retire = true,
        },
        [RES_EXT_PMU] = {
            .id = RES_EXT_PMU,
            .name = "pmu",
            .policy = RES_POLICY_UNTRAPPED_INERT,
            .cptr_mask = 0UL,
            .mdcr_mask = 0UL,
            .scrub_on_retire = false,
        },
        [RES_EXT_SVE] = {
            .id = RES_EXT_SVE,
            .name = "sve",
            .policy = RES_POLICY_DISABLED_TRAPPED,
            .cptr_mask = CPTR_EL2_TZ,
            .mdcr_mask = 0UL,
            .scrub_on_retire = false,
        },
        [RES_EXT_TRACE] = {
            .id = RES_EXT_TRACE,
            .name = "trace",
            .policy = RES_POLICY_DISABLED_TRAPPED,
            .cptr_mask = CPTR_EL2_TTA,
            .mdcr_mask = 0UL,
            .scrub_on_retire = false,
        },
    };

    if ((u32)id >= RES_EXT_COUNT)
        return NULL;
    return &table[id];
}

static inline bool res_trap_config_valid(u64 cptr_el2, u64 mdcr_el2)
{
    if ((cptr_el2 & CPTR_EL2_TZ) == 0UL)
        return false;
    if ((cptr_el2 & CPTR_EL2_TTA) == 0UL)
        return false;
    if ((cptr_el2 & CPTR_EL2_TFP) != 0UL)
        return false;
    if ((cptr_el2 & CPTR_EL2_TCPAC) != 0UL)
        return false;
    if ((mdcr_el2 & MDCR_EL2_TDA) == 0UL)
        return false;
    if ((mdcr_el2 & MDCR_EL2_HPMN_MASK) != 0UL)
        return false;
    return true;
}

/*
 * Memory sanitization and retention classification (per plan G9).
 *
 *   PRIVATE_RAM_INPLACE:    preloaded in-place guest RAM (VM0 rtos.bin, VM1 guest2.bin on 4c).
 *   PRIVATE_RAM_RELOADABLE: source-backed guest RAM (PLAT_LINUX_SOURCE != 0), DTB slack,
 *                           Stage-2 pool pages, and private EL2 vCPU/device state.
 *   EXPLICIT_SHARED:        explicit XVM shared window (vm_xvm_window / PLAT_XVM_SHM_PA).
 *   RETAINED_DIAG:          persistent diagnostic page (.reboot_record / __reboot_page).
 */
enum res_mem_class {
    RES_MEM_PRIVATE_RAM_INPLACE = 0,
    RES_MEM_PRIVATE_RAM_RELOADABLE,
    RES_MEM_EXPLICIT_SHARED,
    RES_MEM_RETAINED_DIAG,
    RES_MEM_CLASS_COUNT,
};

enum res_mem_transition {
    RES_XFER_SAME_DOMAIN_REBOOT = 0,
    RES_XFER_DIFF_OWNER_REUSE,
    RES_XFER_ACL_REVOKE_OR_PEER_EXIT,
    RES_XFER_DIAG_READ,
    RES_XFER_COUNT,
};

enum res_mem_action {
    RES_ACT_RETAIN_IMAGE_SCRUB_STATE = 0,
    RES_ACT_RELOAD_SOURCE_SCRUB_STATE,
    RES_ACT_SCRUB_FULL_BEFORE_HANDOFF,
    RES_ACT_RETAIN_UNMAP_ONLY,
    RES_ACT_RETAIN_PERSISTENT,
    RES_ACT_INVALID,
};

static inline enum res_mem_action res_mem_action_for(enum res_mem_class cls,
                                                     enum res_mem_transition xfer)
{
    static const enum res_mem_action table[RES_MEM_CLASS_COUNT][RES_XFER_COUNT] = {
        [RES_MEM_PRIVATE_RAM_INPLACE] = {
            [RES_XFER_SAME_DOMAIN_REBOOT]      = RES_ACT_RETAIN_IMAGE_SCRUB_STATE,
            [RES_XFER_DIFF_OWNER_REUSE]        = RES_ACT_SCRUB_FULL_BEFORE_HANDOFF,
            [RES_XFER_ACL_REVOKE_OR_PEER_EXIT] = RES_ACT_RETAIN_IMAGE_SCRUB_STATE,
            [RES_XFER_DIAG_READ]               = RES_ACT_INVALID,
        },
        [RES_MEM_PRIVATE_RAM_RELOADABLE] = {
            [RES_XFER_SAME_DOMAIN_REBOOT]      = RES_ACT_RELOAD_SOURCE_SCRUB_STATE,
            [RES_XFER_DIFF_OWNER_REUSE]        = RES_ACT_SCRUB_FULL_BEFORE_HANDOFF,
            [RES_XFER_ACL_REVOKE_OR_PEER_EXIT] = RES_ACT_SCRUB_FULL_BEFORE_HANDOFF,
            [RES_XFER_DIAG_READ]               = RES_ACT_INVALID,
        },
        [RES_MEM_EXPLICIT_SHARED] = {
            [RES_XFER_SAME_DOMAIN_REBOOT]      = RES_ACT_RETAIN_UNMAP_ONLY,
            [RES_XFER_DIFF_OWNER_REUSE]        = RES_ACT_SCRUB_FULL_BEFORE_HANDOFF,
            [RES_XFER_ACL_REVOKE_OR_PEER_EXIT] = RES_ACT_RETAIN_UNMAP_ONLY,
            [RES_XFER_DIAG_READ]               = RES_ACT_INVALID,
        },
        [RES_MEM_RETAINED_DIAG] = {
            [RES_XFER_SAME_DOMAIN_REBOOT]      = RES_ACT_RETAIN_PERSISTENT,
            [RES_XFER_DIFF_OWNER_REUSE]        = RES_ACT_RETAIN_PERSISTENT,
            [RES_XFER_ACL_REVOKE_OR_PEER_EXIT] = RES_ACT_RETAIN_PERSISTENT,
            [RES_XFER_DIAG_READ]               = RES_ACT_RETAIN_PERSISTENT,
        },
    };

    if ((u32)cls >= RES_MEM_CLASS_COUNT || (u32)xfer >= RES_XFER_COUNT)
        return RES_ACT_INVALID;
    return table[cls][xfer];
}

static inline bool res_mem_may_wipe_on_retire(enum res_mem_class cls,
                                              enum res_mem_transition xfer)
{
    return res_mem_action_for(cls, xfer) == RES_ACT_SCRUB_FULL_BEFORE_HANDOFF;
}

static inline bool res_mem_must_preserve(enum res_mem_class cls)
{
    return cls == RES_MEM_EXPLICIT_SHARED || cls == RES_MEM_RETAINED_DIAG;
}

static inline bool res_range_disjoint(u64 a, u64 asz, u64 b, u64 bsz)
{
    if (asz == 0UL || bsz == 0UL)
        return true;
    if (a > ~0ULL - asz || b > ~0ULL - bsz)
        return false;
    return (a + asz <= b) || (b + bsz <= a);
}

#endif /* ESHINE_RESOURCE_POLICY_H */
