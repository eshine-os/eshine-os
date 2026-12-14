/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"

#define MM0_BLOCK (2UL << 20)
#define MM0_KERN_BASE 0x40000000UL
#define MM0_USER_BASE 0x40200000UL

#define MM0_ATTRIDX_NORMAL 0UL
#define MM0_ATTRIDX_DEVICE 1UL
#define MM0_DESC_VALID     (1UL << 0)
#define MM0_AF             (1UL << 10)
#define MM0_SH_INNER       (3UL << 8)
#define MM0_AP_BOTH        (1UL << 6)
#define MM0_AP_EL1         (0UL)
#define MM0_UXN            (1UL << 54)
#define MM0_PXN            (1UL << 53)

#define MM0_DESC_NORMAL_BOTH(pa) \
    ((pa) | MM0_DESC_VALID | (MM0_ATTRIDX_NORMAL << 2) | \
     MM0_AP_BOTH | MM0_SH_INNER | MM0_AF)
#define MM0_DESC_NORMAL_EL1(pa) \
    ((pa) | MM0_DESC_VALID | (MM0_ATTRIDX_NORMAL << 2) | \
     MM0_AP_EL1 | MM0_SH_INNER | MM0_AF)
#define MM0_DESC_DEVICE_EL1(pa) \
    ((pa) | MM0_DESC_VALID | (MM0_ATTRIDX_DEVICE << 2) | \
     MM0_AP_EL1 | MM0_AF | MM0_UXN | MM0_PXN)
#define MM0_DESC_TABLE(pa) ((pa) | 0x3UL)

static u64 mm0_l0[512]    __attribute__((aligned(4096)));
u64 *const rt_mm0_l0 = mm0_l0;
u64 *rt_mm0_l1_dev;
static u64 mm0_l1_dev[512] __attribute__((aligned(4096)));
static u64 mm0_l1_ram[512] __attribute__((aligned(4096)));

/*
 * Leave the user image unmapped here. Each process maps it in its own page
 * table.
 */
#define MM0_DESC_NORMAL_EL1_RO(pa) \
    ((pa) | MM0_DESC_VALID | (MM0_ATTRIDX_NORMAL << 2) | \
     ((1UL << 7) | MM0_AP_EL1) | MM0_SH_INNER | MM0_AF)

void rt_mm0_init(void)
{
    u32 i;
    static u32 built;

    if (!built) {
        built = 1;

        mm0_l0[0] = MM0_DESC_TABLE((u64)mm0_l1_dev);
        mm0_l0[1] = MM0_DESC_TABLE((u64)mm0_l1_ram);

        mm0_l1_dev[0x08000000UL >> 21] = MM0_DESC_DEVICE_EL1(0x08000000UL);
        mm0_l1_dev[0x09000000UL >> 21] = MM0_DESC_DEVICE_EL1(0x09000000UL);
        mm0_l1_dev[0x0A000000UL >> 21] = MM0_DESC_DEVICE_EL1(0x0A000000UL);

        /*
         * Only EL1 may access the shared VM window. Neither EL may execute
         * it.
         */
        mm0_l1_ram[9] = MM0_DESC_NORMAL_EL1(0x41200000UL) | MM0_UXN | MM0_PXN;

        for (i = 0; i < 8; i++) {
            u64 pa = MM0_KERN_BASE + (u64)i * MM0_BLOCK;

            if (i == 0)
                mm0_l1_ram[i] = MM0_DESC_NORMAL_EL1(pa) | MM0_UXN;
            else if (i >= 2 && i <= 5)
                mm0_l1_ram[i] = MM0_DESC_NORMAL_EL1(pa) | MM0_UXN | MM0_PXN;
            else if (i == 7)
                mm0_l1_ram[i] = MM0_DESC_NORMAL_EL1_RO(pa) | MM0_UXN | MM0_PXN;
            else
                mm0_l1_ram[i] = 0;
        }
        rt_mm0_l1_dev = mm0_l1_dev;
    }

    __asm__ volatile("msr mair_el1, %0" :: "r"(0x0044UL) : "memory");
    __asm__ volatile("msr tcr_el1, %0"
                     :: "r"((0x2UL << 32) | (3UL << 12) | 25UL)
                     : "memory");
    __asm__ volatile("msr ttbr0_el1, %0" :: "r"((u64)mm0_l0) : "memory");
    __asm__ volatile("isb");

    {
        u64 v;

        __asm__ volatile("mrs %0, sctlr_el1" : "=r"(v));
        v |= (1UL << 0)
           | (1UL << 2)
           | (1UL << 12);
        __asm__ volatile("msr sctlr_el1, %0" :: "r"(v) : "memory");
        __asm__ volatile("isb");
    }
}
