/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"

#include "include/rt_mmu_defs.h"

static u64 mm0_l0[512]    __attribute__((aligned(4096)));
u64 *const rt_mm0_l0 = mm0_l0;
u64 *rt_mm0_l1_dev;
static u64 mm0_l1_dev[512] __attribute__((aligned(4096)));
static u64 mm0_l1_ram[512] __attribute__((aligned(4096)));

/*
 * Leave the user image unmapped here. Each process maps it in its own page
 * table.
 */
void rt_mm0_init(void)
{
    u32 i;
    static u32 built;

    if (!built) {
        built = 1;

        mm0_l0[0] = AS_TABLE_DESC((u64)mm0_l1_dev);
        mm0_l0[1] = AS_TABLE_DESC((u64)mm0_l1_ram);

        mm0_l1_dev[RT_GICD_BASE >> 21] = AS_BLOCK_DEVICE(RT_GICD_BASE);
        mm0_l1_dev[RT_UART_BASE >> 21] = AS_BLOCK_DEVICE(RT_UART_BASE);
        mm0_l1_dev[RT_VIRTIO_BASE >> 21] = AS_BLOCK_DEVICE(RT_VIRTIO_BASE);

        /*
         * Only EL1 may access the shared VM window. Neither EL may execute
         * it.
         */
        mm0_l1_ram[9] = AS_BLOCK_EL1_DESC(RT_XVM_BASE) | AS_UXN | AS_PXN;

        for (i = 0; i < 8; i++) {
            u64 pa = RT_RAM_BASE + (u64)i * AS_BLOCK;

            if (i == 0)
                mm0_l1_ram[i] = AS_BLOCK_EL1_DESC(pa) | AS_UXN;
            else if (i >= 2 && i <= 5)
                mm0_l1_ram[i] = AS_BLOCK_EL1_DESC(pa) | AS_UXN | AS_PXN;
            else if (i == 7)
                mm0_l1_ram[i] = AS_BLOCK_EL1_RO(pa) | AS_PXN;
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
