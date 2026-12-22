/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "arch/arm64/include/mm.h"
#include "kernel/include/console.h"
#include "kernel/include/types.h"
#include "kernel/include/vcpu.h"
#include "platform/platform.h"

extern char __text_start[];
extern char __text_end[];
extern char __rodata_start[];
extern char __data_start[];
extern char __image_end[];

#define EL2_IMG_L3_BLOCKS 4U  /* Bounded by the image span assertion in linker.ld. */
#define EL2_BLOCK_SIZE    0x200000UL
#define EL2_PAGE_SIZE     0x1000UL
#define EL2_L1_SIZE       (512UL * EL2_BLOCK_SIZE)
#define EL2_RAM_BASE      PLAT_RAM_BASE
#define EL2_RAM_BLOCKS    ((u32)(PLAT_RAM_SIZE / EL2_BLOCK_SIZE))

#define EL2_L1_IDX(addr)    ((u32)((addr) >> 30))
#define EL2_L2_IDX(addr)    ((u32)(((addr) >> 21) & 0x1FFUL))
#define EL2_BLK_ALIGN(addr) ((addr) & ~(EL2_BLOCK_SIZE - 1UL))

#define EL2_DEV_L1_IDX      EL2_L1_IDX(PLAT_GICD_BASE)
#define EL2_RAM_L1_IDX      EL2_L1_IDX(EL2_RAM_BASE)

#define EL2_DESC_TABLE(pa)        (((pa) & 0x0000FFFFFFFFF000UL) | 0x3UL)
#define EL2_DESC_BLOCK(pa, attrs) (((pa) & 0x0000FFFFFFE00000UL) | (attrs) | 0x1UL)
#define EL2_DESC_PAGE(pa, attrs)  (((pa) & 0x0000FFFFFFFFF000UL) | (attrs) | 0x3UL)

static u64 el2_l1[512] __attribute__((aligned(4096)));
static u64 el2_l2_dev[512] __attribute__((aligned(4096)));
static u64 el2_l2_ram[512] __attribute__((aligned(4096)));
static u64 el2_l3_img[EL2_IMG_L3_BLOCKS][512] __attribute__((aligned(4096)));

_Static_assert(EL2_RAM_L1_IDX < 512U && EL2_DEV_L1_IDX < 512U &&
               EL2_DEV_L1_IDX != EL2_RAM_L1_IDX,
               "EL2 device and RAM L1 slots must be distinct and within 39-bit VA");
_Static_assert((EL2_RAM_BASE & (EL2_L1_SIZE - 1UL)) == 0UL &&
               PLAT_RAM_SIZE != 0UL && PLAT_RAM_SIZE <= EL2_L1_SIZE &&
               (PLAT_RAM_SIZE & (EL2_BLOCK_SIZE - 1UL)) == 0UL,
               "EL2 RAM must be 1GB-aligned, 2MB-multiple, and fit in one L1 slot");
_Static_assert(EL2_L1_IDX(PLAT_UART_BASE) == EL2_DEV_L1_IDX &&
               (PLAT_VIRTIO_MMIO_BASE == 0UL ||
                EL2_L1_IDX(PLAT_VIRTIO_MMIO_BASE) == EL2_DEV_L1_IDX),
               "EL2 device windows must share the board device L1 slot");
_Static_assert(PLAT_GICR_RD_BASE >= EL2_BLK_ALIGN(PLAT_GICD_BASE) &&
               PLAT_GICR_RD_BASE + PLAT_GICR_FRAMES * PLAT_GICR_STRIDE <=
               EL2_BLK_ALIGN(PLAT_GICD_BASE) + EL2_BLOCK_SIZE,
               "EL2 GIC redistributors must fit in the GIC 2MB device block");

_Static_assert(PLAT_HOST_CPUS == 4U && PLAT_HOST_CPUS <= PLAT_GICR_FRAMES,
               "CPU map must match four boot stacks and available GIC frames");

static volatile u32 el2_mmu_built;
static volatile u64 el2_mmu_cpu_on[PLAT_HOST_CPUS];

static void el2_mmu_build_tables(void)
{
    u64 text_start = (u64)__text_start;
    u64 text_end = (u64)__text_end;
    u64 rodata_start = (u64)__rodata_start;
    u64 data_start = (u64)__data_start;
    u64 image_end = (u64)__image_end;
    u64 dev_attrs = EL2_S1_ATTR_DEVICE | EL2_S1_AP_RW | EL2_S1_AF | EL2_S1_XN;
    u64 norm_ro_x = EL2_S1_ATTR_NORMAL | EL2_S1_AP_RO | EL2_S1_SH_INNER | EL2_S1_AF;
    u64 norm_ro_xn = norm_ro_x | EL2_S1_XN;
    u64 norm_rw_xn = EL2_S1_ATTR_NORMAL | EL2_S1_AP_RW | EL2_S1_SH_INNER |
                     EL2_S1_AF | EL2_S1_XN;
    u32 l3_used = 0;

    /* Device windows in the board's device L1 slot (2MB-aligned blocks). */
    static const u64 dev_windows[] = { PLAT_EL2_DEV_WINDOWS };
    for (u32 i = 0; i < (u32)(sizeof(dev_windows) / sizeof(dev_windows[0])); i++) {
        u64 base = dev_windows[i];
        el2_l2_dev[EL2_L2_IDX(base)] =
            EL2_DESC_BLOCK(EL2_BLK_ALIGN(base), dev_attrs);
    }

    for (u32 i = 0; i < EL2_RAM_BLOCKS; i++) {
        u64 blk = EL2_RAM_BASE + ((u64)i << 21);

        if (blk + EL2_BLOCK_SIZE > text_start && blk < image_end) {
            u64 *l3;

            if (l3_used >= EL2_IMG_L3_BLOCKS) {
                for (;;)
                    __asm__ volatile("wfi");
            }
            l3 = el2_l3_img[l3_used++];
            el2_l2_ram[i] = EL2_DESC_TABLE((u64)l3);

            for (u32 j = 0; j < 512U; j++) {
                u64 pa = blk + ((u64)j << 12);

                if (pa >= text_start && pa < text_end)
                    l3[j] = EL2_DESC_PAGE(pa, norm_ro_x);
                else if (pa >= rodata_start && pa < data_start)
                    l3[j] = EL2_DESC_PAGE(pa, norm_ro_xn);
                else
                    l3[j] = EL2_DESC_PAGE(pa, norm_rw_xn);
            }
        } else {
            el2_l2_ram[i] = EL2_DESC_BLOCK(blk, norm_rw_xn);
        }
    }

    el2_l1[EL2_DEV_L1_IDX] = EL2_DESC_TABLE((u64)el2_l2_dev);
    el2_l1[EL2_RAM_L1_IDX] = EL2_DESC_TABLE((u64)el2_l2_ram);
    el2_mmu_built = 1U;
}

void el2_mmu_init(void)
{
    u64 sctlr;
    u32 cpu;

    __asm__ volatile("mrs %0, sctlr_el2" : "=r"(sctlr));
    if ((sctlr & EL2_SCTLR_M) != 0UL)
        return;

    if (!el2_mmu_built)
        el2_mmu_build_tables();

    __asm__ volatile("dsb ishst" ::: "memory");
    __asm__ volatile("tlbi alle2is" ::: "memory");
    __asm__ volatile("dsb ish" ::: "memory");
    __asm__ volatile("isb" ::: "memory");

    __asm__ volatile("msr mair_el2, %0" :: "r"(EL2_MAIR_VALUE) : "memory");
    __asm__ volatile("msr tcr_el2, %0" :: "r"(EL2_TCR_VALUE) : "memory");
    __asm__ volatile("msr ttbr0_el2, %0" :: "r"((u64)el2_l1) : "memory");
    __asm__ volatile("isb" ::: "memory");

    __asm__ volatile("mrs %0, sctlr_el2" : "=r"(sctlr));
    sctlr &= ~(EL2_SCTLR_A | EL2_SCTLR_WXN);
    sctlr |= EL2_SCTLR_M | EL2_SCTLR_C | EL2_SCTLR_I;
    __asm__ volatile("msr sctlr_el2, %0" :: "r"(sctlr) : "memory");
    __asm__ volatile("isb" ::: "memory");

    cpu = cpu_id();
    if (cpu < PLAT_HOST_CPUS)
        el2_mmu_cpu_on[cpu] = 1UL;
}

u64 el2_mmu_walk(u64 va)
{
    u64 l1;
    u64 l2;
    u64 l3;
    const u64 *l2_tbl;
    const u64 *l3_tbl;

    if (va >= (1UL << 39))
        return 0UL;

    l1 = el2_l1[(va >> 30) & 0x1FFU];
    if ((l1 & 0x3UL) == 0x1UL)
        return l1;
    if ((l1 & 0x3UL) != 0x3UL)
        return 0UL;

    l2_tbl = (const u64 *)(l1 & 0x0000FFFFFFFFF000UL);
    l2 = l2_tbl[(va >> 21) & 0x1FFU];
    if ((l2 & 0x3UL) == 0x1UL)
        return l2;
    if ((l2 & 0x3UL) != 0x3UL)
        return 0UL;

    l3_tbl = (const u64 *)(l2 & 0x0000FFFFFFFFF000UL);
    l3 = l3_tbl[(va >> 12) & 0x1FFU];
    if ((l3 & 0x3UL) != 0x3UL)
        return 0UL;

    return l3;
}

void el2_mmu_dump(void)
{
    u64 sctlr;
    u64 tcr;
    u64 mair;
    u64 ttbr0;
    u64 cpus = 0;
    u64 text_va = (u64)__text_start;
    u64 rodata_va = (u64)__rodata_start;
    u64 data_va = (u64)__data_start;
    u64 uart_va = PLAT_UART_BASE;

    __asm__ volatile("mrs %0, sctlr_el2" : "=r"(sctlr));
    __asm__ volatile("mrs %0, tcr_el2" : "=r"(tcr));
    __asm__ volatile("mrs %0, mair_el2" : "=r"(mair));
    __asm__ volatile("mrs %0, ttbr0_el2" : "=r"(ttbr0));

    for (u32 i = 0; i < PLAT_HOST_CPUS; i++) {
        if (el2_mmu_cpu_on[i])
            cpus |= (1UL << i);
    }

    console_lock();
    console_puts("el2mmu: sctlr=0x");
    console_puthex(sctlr);
    console_puts(" tcr=0x");
    console_puthex(tcr);
    console_puts(" mair=0x");
    console_puthex(mair);
    console_puts(" ttbr0=0x");
    console_puthex(ttbr0);
    console_puts(" cpus=0x");
    console_puthex(cpus);
    console_puts("\n  text   va=0x");
    console_puthex(text_va);
    console_puts(" desc=0x");
    console_puthex(el2_mmu_walk(text_va));
    console_puts("\n  rodata va=0x");
    console_puthex(rodata_va);
    console_puts(" desc=0x");
    console_puthex(el2_mmu_walk(rodata_va));
    console_puts("\n  data   va=0x");
    console_puthex(data_va);
    console_puts(" desc=0x");
    console_puthex(el2_mmu_walk(data_va));
    console_puts("\n  uart   va=0x");
    console_puthex(uart_va);
    console_puts(" desc=0x");
    console_puthex(el2_mmu_walk(uart_va));
    console_puts("\n");
    console_unlock();
}
