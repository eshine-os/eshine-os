/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "arch/arm64/include/mm.h"
#include "kernel/include/console.h"
#include "kernel/include/types.h"
#include "kernel/include/util.h"
#include "kernel/include/vcpu.h"
#include "platform/platform.h"

extern char __text_start[];
extern char __text_end[];
extern char __rodata_start[];
extern char __data_start[];
extern char __image_end[];

#define EL2_VA_BITS       39U
#define EL2_VA_LIMIT      (1ULL << EL2_VA_BITS)
#define EL2_BLOCK_SIZE    0x200000UL
#define EL2_PAGE_SIZE     0x1000UL
#define EL2_L1_SIZE       (512UL * EL2_BLOCK_SIZE)
#define EL2_OA_MASK       0x0000FFFFFFFFF000UL

#define EL2_L1_IDX(addr)    ((u32)(((addr) >> 30) & 0x1FFUL))
#define EL2_L2_IDX(addr)    ((u32)(((addr) >> 21) & 0x1FFUL))
#define EL2_L3_IDX(addr)    ((u32)(((addr) >> 12) & 0x1FFUL))
#define EL2_BLK_ALIGN(addr) ((addr) & ~(EL2_BLOCK_SIZE - 1UL))

#define EL2_DESC_TABLE(pa)           (((pa) & EL2_OA_MASK) | 0x3UL)
#define EL2_DESC_L1_BLOCK(pa, attrs) (((pa) & 0x0000FFFFC0000000UL) | (attrs) | 0x1UL)
#define EL2_DESC_BLOCK(pa, attrs)    (((pa) & 0x0000FFFFFFE00000UL) | (attrs) | 0x1UL)
#define EL2_DESC_PAGE(pa, attrs)     (((pa) & EL2_OA_MASK) | (attrs) | 0x3UL)

struct el2_window {
    u64 base;
    u64 size;
};

static u64 el2_l1[512] __attribute__((aligned(4096)));
static u64 el2_pt_pool[EL2_PT_POOL_PAGES][512] __attribute__((aligned(4096)));
static u32 el2_pt_used;
static u64 el2_tcr_actual;
static u32 el2_hw_pa_bits;

_Static_assert(PLAT_RAM_SIZE != 0UL &&
               (PLAT_RAM_BASE & (EL2_BLOCK_SIZE - 1UL)) == 0UL &&
               (PLAT_RAM_SIZE & (EL2_BLOCK_SIZE - 1UL)) == 0UL,
               "EL2 RAM must be non-empty and 2MB-aligned");
_Static_assert(PLAT_RAM_BASE < EL2_VA_LIMIT &&
               PLAT_RAM_SIZE <= EL2_VA_LIMIT - PLAT_RAM_BASE,
               "EL2 RAM must fit within 39-bit identity VA space");
_Static_assert(PLAT_HOST_CPUS <= 64 && PLAT_HOST_CPUS <= PLAT_GICR_FRAMES,
               "CPU map must fit online mask and available GIC frames");
_Static_assert((PLAT_EL2_MAP_SIZE & (EL2_BLOCK_SIZE - 1UL)) == 0UL,
               "EL2 image map budget must be 2MB-aligned");

static volatile u32 el2_mmu_built;
static volatile u64 el2_mmu_cpu_on[PLAT_HOST_CPUS];

static void el2_mmu_halt(void)
{
    for (;;)
        __asm__ volatile("wfi");
}

static u32 el2_parange_bits(u32 parange)
{
    static const u32 bits[6] = { 32U, 36U, 40U, 42U, 44U, 48U };

    return bits[parange > 5U ? 5U : parange];
}

static u64 el2_pa_limit(u32 bits)
{
    return (bits >= 64U) ? ~0ULL : (1ULL << bits);
}

static u64 *el2_pt_alloc(void)
{
    u64 *page;
    u32 i;

    if (el2_pt_used >= EL2_PT_POOL_PAGES)
        el2_mmu_halt();
    page = el2_pt_pool[el2_pt_used++];
    for (i = 0; i < 512U; i++)
        page[i] = 0UL;
    return page;
}

static u64 *el2_get_l2(u32 l1_idx)
{
    u64 entry = el2_l1[l1_idx];

    if (entry == 0UL) {
        u64 *l2 = el2_pt_alloc();

        el2_l1[l1_idx] = EL2_DESC_TABLE((u64)l2);
        return l2;
    }
    if ((entry & 0x3UL) != 0x3UL)
        el2_mmu_halt();
    return (u64 *)(entry & EL2_OA_MASK);
}

static void el2_check_range(u64 base, u64 size, u64 max_limit)
{
    if (size == 0UL || base >= max_limit || size > max_limit - base)
        el2_mmu_halt();
}

static bool el2_overlaps(u64 a0, u64 a1, u64 b0, u64 b1)
{
    return a1 > b0 && a0 < b1;
}

static void el2_map_ram_window(u64 base, u64 size, u64 max_limit,
                               u64 text_start, u64 text_end,
                               u64 rodata_start, u64 data_start,
                               u64 image_end)
{
    u64 norm_ro_x = EL2_S1_ATTR_NORMAL | EL2_S1_AP_RO | EL2_S1_SH_INNER | EL2_S1_AF;
    u64 norm_ro_xn = norm_ro_x | EL2_S1_XN;
    u64 norm_rw_xn = EL2_S1_ATTR_NORMAL | EL2_S1_AP_RW | EL2_S1_SH_INNER |
                     EL2_S1_AF | EL2_S1_XN;
    u64 cur = base;
    u64 end = base + size;

    el2_check_range(base, size, max_limit);

    while (cur < end) {
        u64 rem = end - cur;
        u32 l1_idx = EL2_L1_IDX(cur);

        if ((cur & (EL2_L1_SIZE - 1UL)) == 0UL && rem >= EL2_L1_SIZE &&
            !el2_overlaps(cur, cur + EL2_L1_SIZE, text_start, image_end)) {
            if (el2_l1[l1_idx] != 0UL)
                el2_mmu_halt();
            el2_l1[l1_idx] = EL2_DESC_L1_BLOCK(cur, norm_rw_xn);
            cur += EL2_L1_SIZE;
            continue;
        }

        u64 *l2 = el2_get_l2(l1_idx);
        u64 l1_end = (cur & ~(EL2_L1_SIZE - 1UL)) + EL2_L1_SIZE;
        u64 chunk_end = (end < l1_end) ? end : l1_end;

        while (cur < chunk_end) {
            u32 l2_idx = EL2_L2_IDX(cur);

            if (l2[l2_idx] != 0UL)
                el2_mmu_halt();

            if (el2_overlaps(cur, cur + EL2_BLOCK_SIZE, text_start, image_end)) {
                u64 *l3 = el2_pt_alloc();
                u32 j;

                l2[l2_idx] = EL2_DESC_TABLE((u64)l3);
                for (j = 0; j < 512U; j++) {
                    u64 pa = cur + ((u64)j << 12);

                    if (pa >= text_start && pa < text_end)
                        l3[j] = EL2_DESC_PAGE(pa, norm_ro_x);
                    else if (pa >= rodata_start && pa < data_start)
                        l3[j] = EL2_DESC_PAGE(pa, norm_ro_xn);
                    else
                        l3[j] = EL2_DESC_PAGE(pa, norm_rw_xn);
                }
            } else {
                l2[l2_idx] = EL2_DESC_BLOCK(cur, norm_rw_xn);
            }
            cur += EL2_BLOCK_SIZE;
        }
    }
}

static void el2_map_dev_window(u64 base, u64 size, u64 max_limit)
{
    u64 dev_attrs = EL2_S1_ATTR_DEVICE | EL2_S1_AP_RW | EL2_S1_AF | EL2_S1_XN;
    u64 start, end, cur;

    if (size == 0UL)
        return;
    el2_check_range(base, size, max_limit);

    start = EL2_BLK_ALIGN(base);
    end = base + size;
    if (end > max_limit - (EL2_BLOCK_SIZE - 1UL))
        el2_mmu_halt();
    end = (end + EL2_BLOCK_SIZE - 1UL) & ~(EL2_BLOCK_SIZE - 1UL);
    el2_check_range(start, end - start, max_limit);

    for (cur = start; cur < end; cur += EL2_BLOCK_SIZE) {
        u64 *l2 = el2_get_l2(EL2_L1_IDX(cur));
        u32 l2_idx = EL2_L2_IDX(cur);
        u64 desc = EL2_DESC_BLOCK(cur, dev_attrs);

        if (l2[l2_idx] != 0UL && l2[l2_idx] != desc)
            el2_mmu_halt();
        l2[l2_idx] = desc;
    }
}

static void el2_mmu_build_tables(void)
{
    u64 text_start = (u64)__text_start;
    u64 text_end = (u64)__text_end;
    u64 rodata_start = (u64)__rodata_start;
    u64 data_start = (u64)__data_start;
    u64 image_end = (u64)__image_end;
    u64 mmfr0;
    u32 parange, tcr_ps, i;
    u64 hw_limit, max_limit, max_end = 0UL;
    static const struct el2_window ram_windows[] = {
        { PLAT_RAM_BASE, PLAT_RAM_SIZE },
    };
    static const struct el2_window dev_windows[] = {
#if defined(ESHINE_IO_TEST) || defined(ESHINE_IO_LINUX)
        { 0x09050000UL, 0x20000UL }, /* SMMUv3 */
        { 0x10000000UL, 0x400000UL }, /* NVMe and MSI-X BARs */
        { 0x3f000000UL, 0x200000UL }, /* low ECAM */
#endif
        PLAT_EL2_DEV_WINDOWS
    };

    __asm__ volatile("mrs %0, id_aa64mmfr0_el1" : "=r"(mmfr0));
    parange = (u32)(mmfr0 & 0xFUL);
    if (parange > 5U)
        parange = 5U;
    el2_hw_pa_bits = el2_parange_bits(parange);
    hw_limit = el2_pa_limit(el2_hw_pa_bits);
    max_limit = (hw_limit < EL2_VA_LIMIT) ? hw_limit : EL2_VA_LIMIT;

    for (i = 0; i < (u32)(sizeof(ram_windows) / sizeof(ram_windows[0])); i++) {
        el2_check_range(ram_windows[i].base, ram_windows[i].size, max_limit);
        if (ram_windows[i].base + ram_windows[i].size > max_end)
            max_end = ram_windows[i].base + ram_windows[i].size;
    }
    for (i = 0; i < (u32)(sizeof(dev_windows) / sizeof(dev_windows[0])); i++) {
        if (dev_windows[i].size == 0UL)
            continue;
        el2_check_range(dev_windows[i].base, dev_windows[i].size, max_limit);
        if (dev_windows[i].base + dev_windows[i].size > max_end)
            max_end = dev_windows[i].base + dev_windows[i].size;
    }

    tcr_ps = (parange >= 2U) ? 2U : parange;
    while (tcr_ps < parange && max_end > el2_pa_limit(el2_parange_bits(tcr_ps)))
        tcr_ps++;
    if (max_end > el2_pa_limit(el2_parange_bits(tcr_ps)))
        el2_mmu_halt();
    el2_tcr_actual = (EL2_TCR_VALUE & ~EL2_TCR_PS_MASK) |
                     ((u64)tcr_ps << EL2_TCR_PS_SHIFT);

    for (i = 0; i < (u32)(sizeof(dev_windows) / sizeof(dev_windows[0])); i++)
        el2_map_dev_window(dev_windows[i].base, dev_windows[i].size, max_limit);

    for (i = 0; i < (u32)(sizeof(ram_windows) / sizeof(ram_windows[0])); i++)
        el2_map_ram_window(ram_windows[i].base, ram_windows[i].size, max_limit,
                           text_start, text_end, rodata_start, data_start,
                           image_end);

    if ((el2_mmu_walk(text_start) & 0x3UL) != 0x3UL ||
        (el2_mmu_walk(data_start) & 0x3UL) != 0x3UL)
        el2_mmu_halt();

    __asm__ volatile("dsb ishst" ::: "memory");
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
    __asm__ volatile("msr tcr_el2, %0" :: "r"(el2_tcr_actual) : "memory");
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

    if (va >= EL2_VA_LIMIT)
        return 0UL;

    l1 = el2_l1[EL2_L1_IDX(va)];
    if ((l1 & 0x3UL) == 0x1UL)
        return l1;
    if ((l1 & 0x3UL) != 0x3UL)
        return 0UL;

    l2_tbl = (const u64 *)(l1 & EL2_OA_MASK);
    l2 = l2_tbl[EL2_L2_IDX(va)];
    if ((l2 & 0x3UL) == 0x1UL)
        return l2;
    if ((l2 & 0x3UL) != 0x3UL)
        return 0UL;

    l3_tbl = (const u64 *)(l2 & EL2_OA_MASK);
    l3 = l3_tbl[EL2_L3_IDX(va)];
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
    console_puts("\n  pool   used=");
    util_putdec(el2_pt_used);
    console_puts("/");
    util_putdec(EL2_PT_POOL_PAGES);
    console_puts(" pa_bits=");
    util_putdec(el2_hw_pa_bits);
    console_puts("\n");
    console_unlock();
}
