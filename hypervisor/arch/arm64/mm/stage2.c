/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "kernel/include/obs.h"
#include "kernel/include/reboot_record.h"
#include "arch/arm64/include/mm.h"
#include "arch/arm64/mm/stage2_range.h"
#include "platform/platform.h"

#define DSC_TABLE(a)      (((u64)(a) & ~0xFFFULL) | 0x3UL)
#define DSC_SH_INNER      (0x3UL << 8)
#define DSC_MAP(a, attr)  (((u64)(a) & ~0xFFFULL) | ((attr) << 2) | \
                          (0x3UL << 6) | (0x1UL << 10) | 0x1UL | \
                          ((attr) == S2_ATTR_NORMAL ? DSC_SH_INNER : 0UL))
#define DSC_PAGE(a, attr) (DSC_MAP((a), (attr)) | 0x2UL)
#define DSC_XN            (0x3UL << 53)

#define BLK_2M        0x200000UL
#define PG_4K         0x1000UL
#define RAM_IPA_BASE  PLAT_GUEST_RAM_IPA
#define RAM_IPA_END   PLAT_GUEST_RAM_IPA_END

static bool guest_range(u64 pa, u64 size)
{
    return stage2_guest_range(pa, size, (u64)__reboot_page);
}

/* Preflight the entire layout before changing an existing address space. */
static bool stage2_validate(const struct mem_region *mem, u32 n_mem,
                            const struct vm_device *dev, u32 n_dev)
{
    u64 slot = 512;
    u32 i;

    if ((n_mem && !mem) || (n_dev && !dev))
        return false;
    for (i = 0; i < n_mem; i++) {
        const struct mem_region *r = &mem[i];
        u64 base = (r->ipa - RAM_IPA_BASE) >> 21;

        if (!guest_range(r->pa, r->size) || r->size == 0 || (r->size & (BLK_2M - 1)) ||
            (r->ipa & (BLK_2M - 1)) || (r->pa & (BLK_2M - 1)))
            return false;
        if (r->ipa < RAM_IPA_BASE || r->ipa >= RAM_IPA_END ||
            r->size > RAM_IPA_END - r->ipa)
            return false;
        if (base + r->size / BLK_2M > 512)
            return false;
    }

    for (i = 0; i < n_dev; i++) {
        const struct vm_device *d = &dev[i];
        u64 l2i = d->ipa >> 21;

        if (d->size == 0 || (d->ipa & (PG_4K - 1)) || (d->size & (PG_4K - 1)))
            return false;
        if (d->ipa >= RAM_IPA_BASE || d->size > RAM_IPA_BASE - d->ipa)
            return false;
        if (d->attr == S2_ATTR_EMULATED)
            continue;   /* Leave the hole for the MMIO fault handler. */
        if (d->size != PG_4K || !guest_range(d->pa, d->size))
            return false;
        if (d->pa & (PG_4K - 1))
            return false;
        /* All passthrough pages must share the single L3 table. */
        if (l2i >= 512 || (slot != 512 && l2i != slot))
            return false;
        slot = l2i;
    }
    return true;
}

/* Map RAM in 2 MiB blocks and devices one page at a time. */
int stage2_build(struct vm_space *sp, u64 vmid,
                 const struct mem_region *mem, u32 n_mem,
                 const struct vm_device *dev, u32 n_dev)
{
    u32 i, b;

    if (!sp || !stage2_validate(mem, n_mem, dev, n_dev))
        return -1;

    for (i = 0; i < 4; i++)
        sp->pgd[i] = 0;
    for (i = 0; i < 512; i++) {
        sp->l2_dev[i] = 0;
        sp->l2_ram[i] = 0;
        sp->l3_dev[i] = 0;
    }
    sp->pgd[0] = DSC_TABLE(sp->l2_dev);
    sp->pgd[1] = DSC_TABLE(sp->l2_ram);

    for (i = 0; i < n_mem; i++) {
        const struct mem_region *r = &mem[i];
        u64 base = (r->ipa - RAM_IPA_BASE) >> 21;

        for (b = 0; b < r->size / BLK_2M; b++)
            sp->l2_ram[base + b] = DSC_MAP(r->pa + (u64)b * BLK_2M, r->attr);
    }

    for (i = 0; i < n_dev; i++) {
        const struct vm_device *d = &dev[i];
        u64 l2i = d->ipa >> 21;

        if (d->attr == S2_ATTR_EMULATED)
            continue;
        sp->l2_dev[l2i] = DSC_TABLE(sp->l3_dev);
        sp->l3_dev[(d->ipa >> 12) & 0x1FF] = DSC_PAGE(d->pa, d->attr) | DSC_XN;
    }

    if (vmid >= 255UL)
        return -1;
    __asm__ volatile("dsb ishst" ::: "memory");
    sp->vttbr = (u64)sp->pgd | (((vmid + 1UL) & 0xFFUL) << 48);
    return 0;
}

/*
 * VTTBR_EL2 selects the VMID. Complete stage-2 invalidation before
 * invalidating stage-1 and combined translations.
 */
int stage2_window_toggle(struct vm_space *sp, const struct mem_region *window,
                         int on)
{
    u64 saved_vttbr, daif;
    u64 ipa = window->ipa;
    u64 idx, desc;

    if (window->size != BLK_2M || window->attr != S2_ATTR_NORMAL ||
        ipa < RAM_IPA_BASE || ipa >= RAM_IPA_END ||
        !guest_range(window->pa, BLK_2M) ||
        ((ipa | window->pa) & (BLK_2M - 1)))
        return -1;

    idx = (ipa - RAM_IPA_BASE) >> 21;
    desc = DSC_MAP(window->pa, window->attr);
    if (sp->l2_ram[idx] != (on ? 0UL : desc))
        return -1;
    sp->l2_ram[idx] = on ? desc : 0UL;
    __asm__ volatile("mrs %0, daif\n\tmsr daifset, #2" : "=r"(daif) :: "memory");
    __asm__ volatile("dsb ishst\n\t"
                     "mrs %[saved], vttbr_el2\n\t"
                     "msr vttbr_el2, %[target]\n\t"
                     "isb\n\t"
                     "tlbi ipas2e1is, %[ipa_page]\n\t"
                     "dsb ish\n\t"
                     "tlbi vmalle1is\n\t"
                     "dsb ish\n\t"
                     "isb\n\t"
                     "msr vttbr_el2, %[saved]\n\t"
                     "isb"
                     : [saved] "=&r"(saved_vttbr)
                     : [target] "r"(sp->vttbr), [ipa_page] "r"(ipa >> 12)
                     : "memory");
    __asm__ volatile("msr daif, %0" :: "r"(daif) : "memory");
    obs_count_tlbi_flush();
    return 0;
}
