/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_MM_H
#define ESHINE_MM_H

#include "kernel/include/types.h"

/* Use a 4 KiB granule and start the 32-bit IPA walk at level 1. */
#define VTCR_RES1       (1UL << 31)
#define VTCR_PS(ps)     (((u64)(ps) & 7UL) << 16)
#define VTCR_TG0_4K     (0UL << 14)
#define VTCR_SH0_IS     (3UL << 12)
#define VTCR_ORGN0_WB   (3UL << 10)
#define VTCR_IRGN0_WB   (3UL << 8)
#define VTCR_SL0_L1     (1UL << 6)
#define VTCR_T0SZ(t0sz) ((u64)(t0sz) & 0x3FUL)
#define VTCR_VALUE      (VTCR_PS(2UL) | VTCR_SL0_L1 | VTCR_SH0_IS | \
                         VTCR_ORGN0_WB | VTCR_IRGN0_WB | VTCR_T0SZ(32UL))

#define S2_POOL_PAGES   64U
#define S2_MIN_IPA_BITS 32U
#define S2_MAX_IPA_BITS 39U

#define S2_ATTR_NORMAL   0xFUL
#define S2_ATTR_DEVICE   0x1UL
/* Leave emulated devices unmapped so accesses trap to EL2. */
#define S2_ATTR_EMULATED 0xDEUL

/*
 * Stage-2 XN[1:0] (bits [54:53], Arm DDI 0487 D8.4.2 direct permissions):
 *   0b00: executable at EL1 and EL0
 *   0b10: execute-never at EL1 and EL0 (FEAT_XNX), and bit 53 RES0 with
 *         bit 54 XN=1 when FEAT_XNX is not implemented.
 */
#define S2_DESC_XN_SHIFT 53U
#define S2_DESC_XN_MASK  (0x3UL << S2_DESC_XN_SHIFT)
#define S2_DESC_XN_NONE  (0x0UL << S2_DESC_XN_SHIFT)
#define S2_DESC_XN_ALL   (0x2UL << S2_DESC_XN_SHIFT)

struct mem_region { u64 ipa, pa, size, attr; };
/* Use page mappings for devices that share a block with unmapped holes. */
struct vm_device  { u64 ipa, pa, size, attr, dev; };

struct vm_space {
    u64 *pgd;
    u64  vttbr;
    u64  vtcr;
    u32  ipa_bits;
    u32  nr_tables;
};

struct stage2_pool_info {
    u32 total;
    u32 used;
    u32 peak;
};

int stage2_window_toggle(struct vm_space *sp, const struct mem_region *window,
                         int on);
int stage2_build_ipa(struct vm_space *sp, u64 vmid, u32 min_ipa_bits,
                     const struct mem_region *mem, u32 n_mem,
                     const struct vm_device *dev, u32 n_dev);
int stage2_build(struct vm_space *sp, u64 vmid,
                 const struct mem_region *mem, u32 n_mem,
                 const struct vm_device *dev, u32 n_dev);
void stage2_destroy(struct vm_space *sp);
u64 stage2_walk(const struct vm_space *sp, u64 ipa);
void stage2_pool_stats(struct stage2_pool_info *out);

#define EL2_PT_POOL_PAGES      16U

#define EL2_MAIR_NORMAL_WBWA   0xFFUL
#define EL2_MAIR_DEVICE_nGnRnE 0x00UL
#define EL2_MAIR_VALUE         ((EL2_MAIR_NORMAL_WBWA << 0) | \
                                (EL2_MAIR_DEVICE_nGnRnE << 8))

#define EL2_TCR_T0SZ           25UL
#define EL2_TCR_IRGN0_WBWA     (1UL << 8)
#define EL2_TCR_ORGN0_WBWA     (1UL << 10)
#define EL2_TCR_SH0_IS         (3UL << 12)
#define EL2_TCR_TG0_4K         (0UL << 14)
#define EL2_TCR_PS_SHIFT       16U
#define EL2_TCR_PS_MASK        (7UL << EL2_TCR_PS_SHIFT)
#define EL2_TCR_PS_40BIT       (2UL << EL2_TCR_PS_SHIFT)
#define EL2_TCR_RES1           ((1UL << 23) | (1UL << 31))
#define EL2_TCR_VALUE          (EL2_TCR_RES1 | EL2_TCR_PS_40BIT | \
                                EL2_TCR_TG0_4K | EL2_TCR_SH0_IS | \
                                EL2_TCR_ORGN0_WBWA | EL2_TCR_IRGN0_WBWA | \
                                EL2_TCR_T0SZ)

#define EL2_S1_ATTR_NORMAL     (0UL << 2)
#define EL2_S1_ATTR_DEVICE     (1UL << 2)
#define EL2_S1_AP_RW           (0UL << 6)
#define EL2_S1_AP_RO           (2UL << 6)
#define EL2_S1_SH_INNER        (3UL << 8)
#define EL2_S1_AF              (1UL << 10)
#define EL2_S1_XN              (1UL << 54)

#define EL2_SCTLR_M            (1UL << 0)
#define EL2_SCTLR_A            (1UL << 1)
#define EL2_SCTLR_C            (1UL << 2)
#define EL2_SCTLR_I            (1UL << 12)
#define EL2_SCTLR_WXN          (1UL << 19)

void el2_mmu_init(void);
u64 el2_mmu_walk(u64 va);
void el2_mmu_dump(void);

#endif /* ESHINE_MM_H */
