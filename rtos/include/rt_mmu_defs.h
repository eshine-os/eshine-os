/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef RT_MMU_DEFS_H
#define RT_MMU_DEFS_H

#define AS_BLOCK (2UL << 20)
#define AS_PAGE  (1UL << 12)
#define AS_ATTRIDX_DEVICE 1UL
#define AS_ATTRIDX_NORM 0UL
#define AS_AP_BOTH      (1UL << 6)
#define AS_AP_EL1       (0UL)
#define AS_AP_RO        (1UL << 7)
#define AS_SH_INNER     (3UL << 8)
#define AS_AF           (1UL << 10)
#define AS_NG           (1UL << 11)
#define AS_DESC_VALID   (1UL << 0)
#define AS_PXN          (1UL << 53)
#define AS_UXN          (1UL << 54)
/* A shared backing page still has a process-local translation.
 * Only identical EL1 blocks are global across TTBR0 roots. */
#define AS_PAGE_DESC(pa) \
    ((pa) | 0x3UL | (AS_ATTRIDX_NORM << 2) | AS_PXN | \
     AS_SH_INNER | AS_AF | AS_NG)
#define AS_BLOCK_EL1_DESC(pa) \
    ((pa) | AS_DESC_VALID | (AS_ATTRIDX_NORM << 2) | AS_AP_EL1 | \
     AS_SH_INNER | AS_AF | AS_UXN)
#define AS_BLOCK_EL1_RO(pa) \
    (AS_BLOCK_EL1_DESC(pa) | AS_AP_RO)
#define AS_TABLE_DESC(pa) ((pa) | 0x3UL)

#define AS_BLOCK_DEVICE(pa) \
    ((pa) | AS_DESC_VALID | (AS_ATTRIDX_DEVICE << 2) | \
     AS_AP_EL1 | AS_AF | AS_UXN | AS_PXN)

#endif
