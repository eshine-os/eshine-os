/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
/* per-VM stage-2 构建器。4KB 粒度, T0SZ=32, SL0=1(L1 起), PS=40。
 * EL2 恒等映射，表地址可直接取指针值。 */
#include "arch/arm64/include/mm.h"
#include "platform/platform.h"

/* 表描述符: valid|table + next table addr[51:12] */
#define DSC_TABLE(a)      (((u64)(a) & ~0xFFFULL) | 0x3UL)
#define DSC_SH_INNER      (0x3UL << 8)
/* 页/块描述符(DDI 0487 stage-2): addr | MemAttr[5:2] | S2AP[7:6]=RW
 *   | AF(bit10)=1 — AF 必置位,否则首访即 access-flag fault(门禁实测)
 *   | SH[9:8]=0b11 for Normal RAM, consistent with VTCR_EL2.SH0 */
#define DSC_MAP(a, attr)  (((u64)(a) & ~0xFFFULL) | ((attr) << 2) | \
                          (0x3UL << 6) | (0x1UL << 10) | 0x1UL | \
                          ((attr) == S2_ATTR_NORMAL ? DSC_SH_INNER : 0UL))
/* L3 页描述符 bit1=1 */
#define DSC_PAGE(a, attr) (DSC_MAP((a), (attr)) | 0x2UL)
/* XN[54:53]: EL0/EL1 均不可执行(设备页强制) */
#define DSC_XN            (0x3UL << 53)

#define BLK_2M        0x200000UL
#define PG_4K         0x1000UL
#define RAM_IPA_BASE  PLAT_GUEST_RAM_IPA
#define RAM_IPA_END   PLAT_GUEST_RAM_IPA_END

/* RAM 走 l2_ram 2MB block,设备页走 l2_dev→l3_dev 4KB page(强制 XN)。
 * 配置违规(越界/不对齐/表越界)返回 -1,不 panic —— 调用方可礼貌拒绝。 */
int stage2_build(struct vm_space *sp, u64 vmid,
                 const struct mem_region *mem, u32 n_mem,
                 const struct vm_device *dev, u32 n_dev)
{
    u32 i, b;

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

        if (r->size == 0 || (r->size & (BLK_2M - 1)) ||
            (r->ipa & (BLK_2M - 1)) || (r->pa & (BLK_2M - 1)))
            return -1;
        if (r->ipa < RAM_IPA_BASE || r->ipa >= RAM_IPA_END ||
            r->size > RAM_IPA_END - r->ipa)
            return -1;                       /* RAM 段必须在 IPA 1-2GB 内 */
        if (base + r->size / BLK_2M > 512)
            return -1;
        for (b = 0; b < r->size / BLK_2M; b++)
            sp->l2_ram[base + b] = DSC_MAP(r->pa + (u64)b * BLK_2M, r->attr);
    }

    for (i = 0; i < n_dev; i++) {
        const struct vm_device *d = &dev[i];
        u64 l2i = d->ipa >> 21;

        if (d->size == 0 || (d->ipa & (PG_4K - 1)) || (d->size & (PG_4K - 1)))
            return -1;                       /* 页对齐 + 4K 整数倍 */
        if (d->ipa >= RAM_IPA_BASE)
            return -1;                       /* 设备段必须在 IPA 0-1GB 内 */
        if (d->attr == S2_ATTR_EMULATED)
            continue;   /* 仿真设备:不建映射,窗口即陷阱区(第六站);
                          * 第十二站起允许多页——真实设备布局(vGICD 64KB/
                          * vGICR RD+SGI 128KB)天然跨页,反正无映射可建 */
        if (d->size != PG_4K)
            return -1;                       /* 直映射设备单页(现有 l3 布局) */
        if (d->pa & (PG_4K - 1))
            return -1;
        sp->l2_dev[l2i] = DSC_TABLE(sp->l3_dev);
        sp->l3_dev[(d->ipa >> 12) & 0x1FF] = DSC_PAGE(d->pa, d->attr) | DSC_XN;
    }

    sp->vttbr = (u64)sp->pgd | ((vmid & 0xFFUL) << 48);
    return 0;
}

/* 单个 2MB 窗口。VTTBR_EL2 选 VMID，IPAS2E1IS 的操作数为 IPA[47:12]。
 * Stage-2 失效完成后，再清该 VM 的 Stage-1 和组合缓存项。 */
int stage2_window_toggle(struct vm_space *sp, const struct mem_region *window,
                         int on)
{
    u64 saved_vttbr;
    u64 ipa = window->ipa;
    u64 idx, desc;

    if (window->size != BLK_2M || window->attr != S2_ATTR_NORMAL ||
        ipa < RAM_IPA_BASE || ipa >= RAM_IPA_END ||
        ((ipa | window->pa) & (BLK_2M - 1)))
        return -1;

    idx = (ipa - RAM_IPA_BASE) >> 21;
    desc = DSC_MAP(window->pa, window->attr);
    if (sp->l2_ram[idx] != (on ? 0UL : desc))
        return -1;
    sp->l2_ram[idx] = on ? desc : 0UL;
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
    return 0;
}
