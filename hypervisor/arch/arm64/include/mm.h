/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_MM_H
#define ESHINE_MM_H

#include "kernel/include/types.h"

/* Use a 4 KiB granule and start the 32-bit IPA walk at level 1. */
#define VTCR_VALUE  (0x2UL<<16 | 0x1UL<<6 | 0x3UL<<12 | 0x3UL<<10 | 0x3UL<<8 | 32UL)

#define S2_ATTR_NORMAL   0xFUL
#define S2_ATTR_DEVICE   0x1UL
/* Leave emulated devices unmapped so accesses trap to EL2. */
#define S2_ATTR_EMULATED 0xDEUL

struct mem_region { u64 ipa, pa, size, attr; };
/* Use page mappings for devices that share a block with unmapped holes. */
struct vm_device  { u64 ipa, pa, size, attr, dev; };

struct vm_space {
    u64 pgd[512]    __attribute__((aligned(4096)));
    u64 l2_dev[512] __attribute__((aligned(4096)));
    u64 l2_ram[512] __attribute__((aligned(4096)));
    u64 l3_dev[512] __attribute__((aligned(4096)));
    u64 vttbr;
};

int stage2_window_toggle(struct vm_space *sp, const struct mem_region *window,
                         int on);
int stage2_build(struct vm_space *sp, u64 vmid,
                 const struct mem_region *mem, u32 n_mem,
                 const struct vm_device *dev, u32 n_dev);

#define EL2_MAIR_NORMAL_WBWA   0xFFUL
#define EL2_MAIR_DEVICE_nGnRnE 0x00UL
#define EL2_MAIR_VALUE         ((EL2_MAIR_NORMAL_WBWA << 0) | \
                                (EL2_MAIR_DEVICE_nGnRnE << 8))

#define EL2_TCR_T0SZ           25UL
#define EL2_TCR_IRGN0_WBWA     (1UL << 8)
#define EL2_TCR_ORGN0_WBWA     (1UL << 10)
#define EL2_TCR_SH0_IS         (3UL << 12)
#define EL2_TCR_TG0_4K         (0UL << 14)
#define EL2_TCR_PS_40BIT       (2UL << 16)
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
