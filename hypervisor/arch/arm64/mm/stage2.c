/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "arch/arm64/include/mm.h"
#include "arch/arm64/mm/stage2_range.h"
#include "platform/platform.h"

#ifdef ESHINE_HOST_TEST
#include <stdint.h>
#include <string.h>

extern u32 s2_test_hw_parange;
extern u64 s2_test_reserved_page;
extern u32 s2_test_tlbi_count;
extern u64 s2_test_last_tlbi_ipa;
extern u64 s2_test_last_tlbi_vtcr;

static inline u32 s2_hw_parange(void) { return s2_test_hw_parange; }
static inline u64 s2_reserved_page(void) { return s2_test_reserved_page; }
static inline u64 s2_lock(void) { return 0UL; }
static inline void s2_unlock(u64 flags) { (void)flags; }
static inline void s2_barrier_store(void) {}
static inline void s2_tlbi_ipa(u64 vttbr, u64 vtcr, u64 ipa)
{
    (void)vttbr;
    s2_test_last_tlbi_vtcr = vtcr;
    s2_test_last_tlbi_ipa = ipa;
}
static inline void s2_count_tlbi(void) { s2_test_tlbi_count++; }
#else
#include "kernel/include/obs.h"
#include "kernel/include/reboot_record.h"
#include "kernel/include/spinlock.h"

static volatile u64 s2_pool_lock_word __attribute__((aligned(8)));

static inline u32 s2_hw_parange(void)
{
    u64 mmfr0;

    __asm__ volatile("mrs %0, id_aa64mmfr0_el1" : "=r"(mmfr0));
    return (u32)(mmfr0 & 0xFUL);
}

static inline u64 s2_reserved_page(void)
{
    return (u64)__reboot_page;
}

static inline u64 s2_lock(void)
{
    return el2_spin_acquire(&s2_pool_lock_word, true, false);
}

static inline void s2_unlock(u64 flags)
{
    el2_spin_release(&s2_pool_lock_word, flags, false);
}

static inline void s2_barrier_store(void)
{
    __asm__ volatile("dsb ishst" ::: "memory");
}

static inline void s2_tlbi_ipa(u64 vttbr, u64 vtcr, u64 ipa)
{
    u64 saved_vttbr, saved_vtcr, daif;

    __asm__ volatile("mrs %0, daif\n\tmsr daifset, #2" : "=r"(daif) :: "memory");
    __asm__ volatile("dsb ishst\n\t"
                     "mrs %[sv_vttbr], vttbr_el2\n\t"
                     "mrs %[sv_vtcr], vtcr_el2\n\t"
                     "msr vtcr_el2, %[vtcr]\n\t"
                     "msr vttbr_el2, %[target]\n\t"
                     "isb\n\t"
                     "tlbi ipas2e1is, %[ipa_page]\n\t"
                     "dsb ish\n\t"
                     "tlbi vmalle1is\n\t"
                     "dsb ish\n\t"
                     "isb\n\t"
                     "msr vttbr_el2, %[sv_vttbr]\n\t"
                     "msr vtcr_el2, %[sv_vtcr]\n\t"
                     "isb"
                     : [sv_vttbr] "=&r"(saved_vttbr), [sv_vtcr] "=&r"(saved_vtcr)
                     : [target] "r"(vttbr), [vtcr] "r"(vtcr), [ipa_page] "r"(ipa >> 12)
                     : "memory");
    __asm__ volatile("msr daif, %0" :: "r"(daif) : "memory");
}

static inline void s2_count_tlbi(void)
{
    obs_count_tlbi_flush();
}
#endif

#define OA_MASK           0x0000FFFFFFFFF000ULL
#define DSC_TABLE(a)      (((u64)(a) & OA_MASK) | 0x3UL)
#define DSC_SH_INNER      (0x3UL << 8)
#define DSC_MAP(a, attr)  (((u64)(a) & OA_MASK) | ((attr) << 2) | \
                          (0x3UL << 6) | (0x1UL << 10) | 0x1UL | \
                          ((attr) == S2_ATTR_NORMAL ? DSC_SH_INNER : 0UL))
#define DSC_PAGE(a, attr) (DSC_MAP((a), (attr)) | 0x2UL)
#define DSC_XN            S2_DESC_XN_ALL

#define L1_1G         0x40000000ULL
#define BLK_2M        0x200000ULL
#define PG_4K         0x1000ULL

#define S2_PTR_ADDR(p) ((u64)(unsigned long)(p))

_Static_assert(S2_POOL_PAGES <= 64U, "Stage-2 pool bitmap fits in u64");

static u64 s2_pool_pages[S2_POOL_PAGES][512] __attribute__((aligned(4096)));
static u64 s2_pool_bitmap;
static u32 s2_pool_used;
static u32 s2_pool_peak;

static u32 s2_parange_bits(u32 parange)
{
    static const u32 bits[6] = { 32U, 36U, 40U, 42U, 44U, 48U };

    return bits[parange > 5U ? 5U : parange];
}

static u64 s2_bits_limit(u32 bits)
{
    return (bits >= 64U) ? ~0ULL : (1ULL << bits);
}

static bool s2_range_valid_u64(u64 base, u64 size, u64 limit)
{
    return size != 0ULL && base < limit && size <= limit - base;
}

static bool s2_ranges_overlap(u64 a_base, u64 a_size, u64 b_base, u64 b_size)
{
    return a_base < b_base + b_size && b_base < a_base + a_size;
}

static bool guest_range(u64 pa, u64 size)
{
    return stage2_guest_range(pa, size, s2_reserved_page());
}

static u64 *s2_pool_alloc_locked(void)
{
    u32 i;

    for (i = 0; i < S2_POOL_PAGES; i++) {
        u64 bit = 1ULL << i;

        if ((s2_pool_bitmap & bit) != 0ULL)
            continue;
        s2_pool_bitmap |= bit;
        s2_pool_used++;
        if (s2_pool_used > s2_pool_peak)
            s2_pool_peak = s2_pool_used;
        for (u32 j = 0; j < 512U; j++)
            s2_pool_pages[i][j] = 0ULL;
        return s2_pool_pages[i];
    }
    return 0;
}

static void s2_pool_free_locked(u64 *page)
{
    u64 addr = S2_PTR_ADDR(page);
    u64 base = S2_PTR_ADDR(s2_pool_pages[0]);
    u64 span = (u64)sizeof(s2_pool_pages);
    u64 stride = (u64)sizeof(s2_pool_pages[0]);
    u32 idx;
    u64 bit;

    if (!page || addr < base || addr >= base + span)
        return;
    if ((addr - base) % stride != 0ULL)
        return;
    idx = (u32)((addr - base) / stride);
    bit = 1ULL << idx;
    if ((s2_pool_bitmap & bit) == 0ULL)
        return;
    for (u32 j = 0; j < 512U; j++)
        s2_pool_pages[idx][j] = 0ULL;
    s2_pool_bitmap &= ~bit;
    if (s2_pool_used > 0U)
        s2_pool_used--;
}

static u64 *s2_pool_alloc(void)
{
    u64 flags = s2_lock();
    u64 *page = s2_pool_alloc_locked();

    s2_unlock(flags);
    return page;
}

static void s2_space_zero(struct vm_space *sp)
{
    sp->pgd = 0;
    sp->vttbr = 0ULL;
    sp->vtcr = 0ULL;
    sp->ipa_bits = 0U;
    sp->nr_tables = 0U;
}

void stage2_pool_stats(struct stage2_pool_info *out)
{
    u64 flags;

    if (!out)
        return;
    flags = s2_lock();
    out->total = S2_POOL_PAGES;
    out->used = s2_pool_used;
    out->peak = s2_pool_peak;
    s2_unlock(flags);
}

void stage2_destroy(struct vm_space *sp)
{
    u64 flags;
    u32 l1, l2;

    if (!sp)
        return;
    if (!sp->pgd) {
        s2_space_zero(sp);
        return;
    }

    flags = s2_lock();
    for (l1 = 0; l1 < 512U; l1++) {
        u64 d1 = sp->pgd[l1];

        if ((d1 & 0x3UL) != 0x3UL)
            continue;
        u64 *l2_tbl = (u64 *)(unsigned long)(d1 & OA_MASK);

        for (l2 = 0; l2 < 512U; l2++) {
            u64 d2 = l2_tbl[l2];

            if ((d2 & 0x3UL) != 0x3UL)
                continue;
            s2_pool_free_locked((u64 *)(unsigned long)(d2 & OA_MASK));
        }
        s2_pool_free_locked(l2_tbl);
    }
    s2_pool_free_locked(sp->pgd);
    s2_unlock(flags);
    s2_space_zero(sp);
}

u64 stage2_walk(const struct vm_space *sp, u64 ipa)
{
    u64 d1, d2, d3;
    const u64 *l2_tbl, *l3_tbl;

    if (!sp || !sp->pgd || sp->ipa_bits < S2_MIN_IPA_BITS ||
        sp->ipa_bits > S2_MAX_IPA_BITS)
        return 0ULL;
    if (ipa >= s2_bits_limit(sp->ipa_bits))
        return 0ULL;

    d1 = sp->pgd[(ipa >> 30) & 0x1FFU];
    if ((d1 & 0x3UL) == 0x1UL)
        return d1;
    if ((d1 & 0x3UL) != 0x3UL)
        return 0ULL;

    l2_tbl = (const u64 *)(unsigned long)(d1 & OA_MASK);
    d2 = l2_tbl[(ipa >> 21) & 0x1FFU];
    if ((d2 & 0x3UL) == 0x1UL)
        return d2;
    if ((d2 & 0x3UL) != 0x3UL)
        return 0ULL;

    l3_tbl = (const u64 *)(unsigned long)(d2 & OA_MASK);
    d3 = l3_tbl[(ipa >> 12) & 0x1FFU];
    if ((d3 & 0x3UL) != 0x3UL)
        return 0ULL;
    return d3;
}

static bool s2_l1_has_other_region(u64 l1_base, u32 skip_mem,
                                   const struct mem_region *mem, u32 n_mem,
                                   const struct vm_device *dev, u32 n_dev)
{
    u32 i;

    for (i = 0; i < n_mem; i++) {
        if (i == skip_mem)
            continue;
        if (s2_ranges_overlap(l1_base, L1_1G, mem[i].ipa, mem[i].size))
            return true;
    }
    for (i = 0; i < n_dev; i++) {
        if (dev[i].attr == S2_ATTR_EMULATED)
            continue;
        if (s2_ranges_overlap(l1_base, L1_1G, dev[i].ipa, dev[i].size))
            return true;
    }
    return false;
}

/* Preflight the entire layout before allocating or changing an address space. */
static bool stage2_validate(u32 min_ipa_bits, u32 *out_ipa_bits, u32 *out_ps,
                            const struct mem_region *mem, u32 n_mem,
                            const struct vm_device *dev, u32 n_dev)
{
    u32 parange = s2_hw_parange();
    u32 hw_ps = (parange > 5U) ? 5U : parange;
    u32 hw_pa_bits = s2_parange_bits(hw_ps);
    u64 hw_pa_limit = s2_bits_limit(hw_pa_bits);
    u32 max_ipa_cap = (hw_pa_bits < S2_MAX_IPA_BITS) ? hw_pa_bits : S2_MAX_IPA_BITS;
    u64 max_ipa_limit = s2_bits_limit(max_ipa_cap);
    u64 max_ipa_end = 0ULL;
    u32 ipa_bits;
    u32 i, j;

    if ((n_mem && !mem) || (n_dev && !dev))
        return false;
    if (min_ipa_bits < S2_MIN_IPA_BITS || min_ipa_bits > max_ipa_cap)
        return false;

    for (i = 0; i < n_mem; i++) {
        const struct mem_region *r = &mem[i];

        if (!s2_range_valid_u64(r->ipa, r->size, max_ipa_limit) ||
            !s2_range_valid_u64(r->pa, r->size, hw_pa_limit))
            return false;
        if ((r->size & (BLK_2M - 1ULL)) || (r->ipa & (BLK_2M - 1ULL)) ||
            (r->pa & (BLK_2M - 1ULL)))
            return false;
        if (!guest_range(r->pa, r->size))
            return false;
        if (r->ipa + r->size > max_ipa_end)
            max_ipa_end = r->ipa + r->size;
    }

    for (i = 0; i < n_dev; i++) {
        const struct vm_device *d = &dev[i];

        if (!s2_range_valid_u64(d->ipa, d->size, max_ipa_limit))
            return false;
        if ((d->ipa & (PG_4K - 1ULL)) || (d->size & (PG_4K - 1ULL)))
            return false;
        if (d->ipa + d->size > max_ipa_end)
            max_ipa_end = d->ipa + d->size;
        if (d->attr == S2_ATTR_EMULATED)
            continue;   /* Leave the hole for the MMIO fault handler. */
        if (!s2_range_valid_u64(d->pa, d->size, hw_pa_limit) ||
            (d->pa & (PG_4K - 1ULL)) || !guest_range(d->pa, d->size))
            return false;
    }

    for (i = 0; i < n_mem; i++) {
        for (j = i + 1U; j < n_mem; j++) {
            if (s2_ranges_overlap(mem[i].ipa, mem[i].size,
                                  mem[j].ipa, mem[j].size))
                return false;
        }
        for (j = 0; j < n_dev; j++) {
            if (s2_ranges_overlap(mem[i].ipa, mem[i].size,
                                  dev[j].ipa, dev[j].size))
                return false;
        }
    }
    for (i = 0; i < n_dev; i++) {
        for (j = i + 1U; j < n_dev; j++) {
            if (s2_ranges_overlap(dev[i].ipa, dev[i].size,
                                  dev[j].ipa, dev[j].size))
                return false;
        }
    }

    ipa_bits = min_ipa_bits;
    while (ipa_bits < max_ipa_cap && max_ipa_end > s2_bits_limit(ipa_bits))
        ipa_bits++;
    if (max_ipa_end > s2_bits_limit(ipa_bits))
        return false;

    *out_ipa_bits = ipa_bits;
    *out_ps = hw_ps;
    return true;
}

static u64 *s2_get_or_alloc_child(u64 *parent, u32 idx, u32 *nr_tables)
{
    u64 entry = parent[idx];

    if (entry == 0ULL) {
        u64 *child = s2_pool_alloc();

        if (!child)
            return 0;
        parent[idx] = DSC_TABLE(S2_PTR_ADDR(child));
        (*nr_tables)++;
        return child;
    }
    if ((entry & 0x3UL) != 0x3UL)
        return 0;
    return (u64 *)(unsigned long)(entry & OA_MASK);
}

int stage2_build_ipa(struct vm_space *sp, u64 vmid, u32 min_ipa_bits,
                     const struct mem_region *mem, u32 n_mem,
                     const struct vm_device *dev, u32 n_dev)
{
    struct vm_space next;
    u32 ipa_bits = 0U, hw_ps = 0U;
    u32 i;

    if (!sp || vmid >= 255UL)
        return -1;
    if (!stage2_validate(min_ipa_bits, &ipa_bits, &hw_ps, mem, n_mem, dev, n_dev))
        return -1;

    s2_space_zero(&next);
    next.pgd = s2_pool_alloc();
    if (!next.pgd)
        return -1;
    next.nr_tables = 1U;

    for (i = 0; i < n_mem; i++) {
        const struct mem_region *r = &mem[i];
        u64 cur_ipa = r->ipa;
        u64 cur_pa = r->pa;
        u64 rem = r->size;

        while (rem > 0ULL) {
            u32 l1 = (u32)((cur_ipa >> 30) & 0x1FFU);
            u64 *l2_tbl;
            u32 l2;

            if (((cur_ipa | cur_pa) & (L1_1G - 1ULL)) == 0ULL &&
                rem >= L1_1G && next.pgd[l1] == 0ULL &&
                !s2_l1_has_other_region(cur_ipa, i, mem, n_mem, dev, n_dev)) {
                next.pgd[l1] = DSC_MAP(cur_pa, r->attr);
                cur_ipa += L1_1G;
                cur_pa += L1_1G;
                rem -= L1_1G;
                continue;
            }

            l2_tbl = s2_get_or_alloc_child(next.pgd, l1, &next.nr_tables);
            if (!l2_tbl)
                goto fail;
            l2 = (u32)((cur_ipa >> 21) & 0x1FFU);
            if (l2_tbl[l2] != 0ULL)
                goto fail;
            l2_tbl[l2] = DSC_MAP(cur_pa, r->attr);
            cur_ipa += BLK_2M;
            cur_pa += BLK_2M;
            rem -= BLK_2M;
        }
    }

    for (i = 0; i < n_dev; i++) {
        const struct vm_device *d = &dev[i];
        u64 cur_ipa, cur_pa, rem;

        if (d->attr == S2_ATTR_EMULATED)
            continue;
        cur_ipa = d->ipa;
        cur_pa = d->pa;
        rem = d->size;
        while (rem > 0ULL) {
            u32 l1 = (u32)((cur_ipa >> 30) & 0x1FFU);
            u32 l2 = (u32)((cur_ipa >> 21) & 0x1FFU);
            u32 l3 = (u32)((cur_ipa >> 12) & 0x1FFU);
            u64 *l2_tbl = s2_get_or_alloc_child(next.pgd, l1, &next.nr_tables);
            u64 *l3_tbl;

            if (!l2_tbl)
                goto fail;
            l3_tbl = s2_get_or_alloc_child(l2_tbl, l2, &next.nr_tables);
            if (!l3_tbl || l3_tbl[l3] != 0ULL)
                goto fail;
            l3_tbl[l3] = DSC_PAGE(cur_pa, d->attr) | DSC_XN;
            cur_ipa += PG_4K;
            cur_pa += PG_4K;
            rem -= PG_4K;
        }
    }

    s2_barrier_store();
    next.ipa_bits = ipa_bits;
    next.vtcr = VTCR_RES1 | VTCR_PS(hw_ps) | VTCR_TG0_4K | VTCR_SH0_IS |
                VTCR_ORGN0_WB | VTCR_IRGN0_WB | VTCR_SL0_L1 |
                VTCR_T0SZ(64U - ipa_bits);
    next.vttbr = S2_PTR_ADDR(next.pgd) | (((vmid + 1UL) & 0xFFUL) << 48);

    stage2_destroy(sp);
    *sp = next;
    return 0;

fail:
    stage2_destroy(&next);
    return -1;
}

int stage2_build(struct vm_space *sp, u64 vmid,
                 const struct mem_region *mem, u32 n_mem,
                 const struct vm_device *dev, u32 n_dev)
{
    return stage2_build_ipa(sp, vmid, PLAT_GUEST_IPA_BITS, mem, n_mem, dev, n_dev);
}

/*
 * VTTBR_EL2 selects the VMID. Complete stage-2 invalidation before
 * invalidating stage-1 and combined translations.
 */
int stage2_window_toggle(struct vm_space *sp, const struct mem_region *window,
                         int on)
{
    u32 parange = s2_hw_parange();
    u32 hw_pa_bits = s2_parange_bits(parange > 5U ? 5U : parange);
    u64 hw_pa_limit = s2_bits_limit(hw_pa_bits);
    u64 ipa_limit;
    u64 ipa, desc, d1;
    u32 l1, l2;
    u64 *l2_tbl;

    if (!sp || !sp->pgd || !window || sp->ipa_bits < S2_MIN_IPA_BITS ||
        sp->ipa_bits > S2_MAX_IPA_BITS)
        return -1;
    ipa_limit = s2_bits_limit(sp->ipa_bits);
    ipa = window->ipa;

    if (window->size != BLK_2M || window->attr != S2_ATTR_NORMAL ||
        !s2_range_valid_u64(ipa, BLK_2M, ipa_limit) ||
        !s2_range_valid_u64(window->pa, BLK_2M, hw_pa_limit) ||
        !guest_range(window->pa, BLK_2M) ||
        ((ipa | window->pa) & (BLK_2M - 1ULL)))
        return -1;

    l1 = (u32)((ipa >> 30) & 0x1FFU);
    l2 = (u32)((ipa >> 21) & 0x1FFU);
    d1 = sp->pgd[l1];
    if ((d1 & 0x3UL) == 0x1UL)
        return -1;
    if (d1 == 0ULL) {
        if (!on)
            return -1;
        l2_tbl = s2_pool_alloc();
        if (!l2_tbl)
            return -1;
        sp->pgd[l1] = DSC_TABLE(S2_PTR_ADDR(l2_tbl));
        sp->nr_tables++;
    } else if ((d1 & 0x3UL) != 0x3UL) {
        return -1;
    } else {
        l2_tbl = (u64 *)(unsigned long)(d1 & OA_MASK);
    }

    desc = DSC_MAP(window->pa, window->attr);
    if (l2_tbl[l2] != (on ? 0ULL : desc))
        return -1;
    l2_tbl[l2] = on ? desc : 0ULL;
    s2_tlbi_ipa(sp->vttbr, sp->vtcr, ipa);
    s2_count_tlbi();
    return 0;
}
