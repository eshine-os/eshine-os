/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */

#include "drivers/include/vgic.h"

#define GICD_IROUTER_BASE 0x6100u
#define GICD_IROUTER_MASK 0x000000FF80FFFFFFUL
#define GICD_IROUTER_IRM  (1UL << 31)

static u64 vgic_dist_lock(struct vgic *g)
{
    u64 d;

    __asm__ volatile("mrs %0, daif" : "=r"(d));
    __asm__ volatile("msr daifset, #0xf" ::: "memory");
    for (;;) {
        u64 val, ok;

        __asm__ volatile("ldaxr %0, [%1]"
                         : "=r"(val) : "r"(&g->lock) : "memory");
        if (!val) {
            __asm__ volatile("stxr %w0, %2, [%1]"
                             : "=&r"(ok)
                             : "r"(&g->lock), "r"(1UL) : "memory");
            if (!ok)
                return d;
        }
        __asm__ volatile("wfe");
    }
}

static void vgic_dist_unlock(struct vgic *g, u64 d)
{
    __asm__ volatile("stlr %0, [%1]" :: "r"(0UL), "r"(&g->lock) : "memory");
    __asm__ volatile("sev");
    __asm__ volatile("msr daif, %0" :: "r"(d) : "memory");
}

static u64 word_read(u32 v, u32 off, u32 size)
{
    return ((u64)v >> ((off & 3UL) * 8UL)) &
           (size == 1u ? 0xFFu : size == 2u ? 0xFFFFu : 0xFFFFFFFFu);
}

static void word_write(u32 *reg, u32 off, u32 size, u64 val)
{
    u32 shift = (off & 3UL) * 8UL;
    u32 mask = size == 1u ? 0xFFu : size == 2u ? 0xFFFFu : 0xFFFFFFFFu;

    *reg = (*reg & ~(mask << shift)) | (((u32)val & mask) << shift);
}

static u64 bytes_read(const u8 *base, u32 off, u32 size)
{
    u64 v = 0;
    u32 i;

    for (i = 0; i < size; i++)
        v |= (u64)base[off + i] << (i * 8UL);
    return v;
}

static void bytes_write(u8 *base, u32 off, u32 size, u64 val)
{
    u32 i;

    for (i = 0; i < size; i++)
        base[off + i] = (u8)(val >> (i * 8UL));
}

void vgic_reset(struct vgic *g, u32 nframes)
{
    unsigned int i, f;

    g->lock = 0;
    g->nframes = nframes > VGIC_MAX_FRAMES ? VGIC_MAX_FRAMES
                                           : (nframes ? nframes : 1u);
    g->dist_ctlr = 0;
    for (i = 0; i < VGIC_SPI_WORDS; i++) {
        g->dist_igroupr[i] = 0;
        g->dist_isenabler[i] = 0;
        g->dist_ipendr[i] = 0;
        g->dist_iactiver[i] = 0;
    }
    for (i = 0; i < 2u * VGIC_SPI_WORDS; i++)
        g->dist_icfgr[i] = 0;
    for (i = 0; i < VGIC_SPI_COUNT; i++) {
        g->dist_ipriorityr[i] = 0;
        g->dist_irouter[i] = 0;
    }
    for (f = 0; f < VGIC_MAX_FRAMES; f++) {
        g->rd_ctlr[f] = 0;
        g->rd_waker[f] = 0;
        g->sgi_igroupr0[f] = 0;
        g->sgi_isenabler0[f] = 0;
        g->sgi_ipendr0[f] = 0;
        g->sgi_iactiver0[f] = 0;
        g->sgi_icfgr0[f] = 0;
        g->sgi_icfgr1[f] = 0;
        for (i = 0; i < VGIC_SGI_BYTES; i++)
            g->sgi_ipriorityr[f][i] = 0;
    }
}

static u32 dist_family_base(u32 off)
{
    static const u32 bases[7] = { 0x080u, 0x100u, 0x180u, 0x200u,
                                  0x280u, 0x300u, 0x380u };
    u32 i;

    for (i = 0; i < 7; i++)
        if (off >= bases[i] && off < bases[i] + 0x80u)
            return bases[i];
    return 0xFFFFFFFFu;
}

u64 vgic_dist_mmio_read(struct vgic *g, u32 off, u32 size)
{
    u64 flags, ret = 0;
    u32 base, n;

    if (size == 0u || size > 8u)
        return 0;
    if (off == 0xFFE8u)
        return 0x30u;
    if (off == 0x004u)                  /* Report VGIC_SPI_WORDS banks of SPIs. */
        return word_read(VGIC_SPI_WORDS & 0x1Fu, off, size);
    if (off == 0x008u)
        return word_read(0x45533000u, off, size);

    flags = vgic_dist_lock(g);
    if (off == 0x000u) {
        ret = word_read(g->dist_ctlr, off, size);
        goto out;
    }
    /* GICD_IPRIORITYR: 0x400..0x41F belong to GICR; SPIs live at 0x420+. */
    if (off >= 0x420u && off < 0x420u + VGIC_SPI_COUNT &&
        size <= 4u && size <= (0x420u + VGIC_SPI_COUNT) - off) {
        ret = bytes_read(g->dist_ipriorityr, off - 0x420u, size);
        goto out;
    }
    /* GICD_ICFGR: 2 bits per INTID; n=0,1 belong to GICR, SPIs start at n=2. */
    if (off >= 0xC08u && off < 0xD00u && (off & 3UL) == 0 && size <= 4u) {
        n = (off - 0xC08u) >> 2;
        if (n < 2u * VGIC_SPI_WORDS)
            ret = word_read(g->dist_icfgr[n], off, size);
        goto out;
    }
    /* GICD_IROUTER<32..>: 64-bit routing entry per SPI starting at 0x6100. */
    if (off >= GICD_IROUTER_BASE &&
        off < GICD_IROUTER_BASE + 8u * VGIC_SPI_COUNT) {
        u32 ro = off - GICD_IROUTER_BASE;
        u32 idx = ro >> 3;

        if (size == 8u && (ro & 7u) == 0u)
            ret = g->dist_irouter[idx];
        else if (size == 4u && (ro & 3u) == 0u)
            ret = (ro & 4u) ? (g->dist_irouter[idx] >> 32)
                            : (g->dist_irouter[idx] & 0xFFFFFFFFUL);
        goto out;
    }
    base = dist_family_base(off);
    if (base == 0xFFFFFFFFu || (off & 3UL) != 0 || size > 4u)
        goto out;
    /* The redistributor handles INTIDs 0 through 31. */
    n = (off - base) >> 2;
    if (n == 0u)
        goto out;
    n -= 1u;
    if (n >= VGIC_SPI_WORDS)
        goto out;
    switch (base) {
    case 0x080u:
        ret = word_read(g->dist_igroupr[n], off, size);
        break;
    case 0x100u:
    case 0x180u:
        ret = word_read(g->dist_isenabler[n], off, size);
        break;
    case 0x200u:
    case 0x280u:
        ret = word_read(g->dist_ipendr[n], off, size);
        break;
    default:
        ret = word_read(g->dist_iactiver[n], off, size);
        break;
    }
out:
    vgic_dist_unlock(g, flags);
    return ret;
}

void vgic_dist_mmio_write(struct vgic *g, u32 off, u64 val, u32 size)
{
    u64 flags;
    u32 base, n;

    if (size == 0u || size > 8u)
        return;

    flags = vgic_dist_lock(g);
    if (off == 0x000u) {
        word_write(&g->dist_ctlr, off, size, val & 0x13u);
        goto out;
    }
    if (off == 0xF00u) {
        u32 v = (u32)val;
        u32 intid = v & 0xFu;
        u32 tlf = (v >> 24) & 3u;
        u32 list = (v >> 16) & 0xFFu;
        u32 f;

        for (f = 0; f < g->nframes; f++) {
            int hit = (tlf == 0u && ((list >> f) & 1u)) || (tlf == 1u);

            if (tlf == 2u)
                hit = 0;
            if (hit)
                g->sgi_ipendr0[f] |= 1u << intid;
        }
        goto out;
    }
    if (off >= 0x420u && off < 0x420u + VGIC_SPI_COUNT &&
        size <= 4u && size <= (0x420u + VGIC_SPI_COUNT) - off) {
        bytes_write(g->dist_ipriorityr, off - 0x420u, size, val);
        goto out;
    }
    if (off >= 0xC08u && off < 0xD00u && (off & 3UL) == 0 && size <= 4u) {
        n = (off - 0xC08u) >> 2;
        if (n < 2u * VGIC_SPI_WORDS)
            word_write(&g->dist_icfgr[n], off, size, val);
        goto out;
    }
    if (off >= GICD_IROUTER_BASE &&
        off < GICD_IROUTER_BASE + 8u * VGIC_SPI_COUNT) {
        u32 ro = off - GICD_IROUTER_BASE;
        u32 idx = ro >> 3;

        if (size == 8u && (ro & 7u) == 0u) {
            g->dist_irouter[idx] = val & GICD_IROUTER_MASK;
        } else if (size == 4u && (ro & 3u) == 0u) {
            if (ro & 4u)
                g->dist_irouter[idx] =
                    (g->dist_irouter[idx] & 0xFFFFFFFFUL) |
                    ((val & 0xFFUL) << 32);
            else
                g->dist_irouter[idx] =
                    (g->dist_irouter[idx] & ~0xFFFFFFFFUL) |
                    (val & 0x80FFFFFFUL);
        }
        goto out;
    }
    base = dist_family_base(off);
    if (base == 0xFFFFFFFFu || (off & 3UL) != 0 || size > 4u)
        goto out;
    n = (off - base) >> 2;
    if (n == 0u)
        goto out;
    n -= 1u;
    if (n >= VGIC_SPI_WORDS)
        goto out;
    if (base == 0x080u) {
        word_write(&g->dist_igroupr[n], off, size, val);
    } else if (base == 0x100u) {
        g->dist_isenabler[n] |= (u32)val;
    } else if (base == 0x180u) {
        g->dist_isenabler[n] &= ~(u32)val;
    } else if (base == 0x200u) {
        g->dist_ipendr[n] |= (u32)val;
    } else if (base == 0x280u) {
        g->dist_ipendr[n] &= ~(u32)val;
    } else if (base == 0x300u) {
        g->dist_iactiver[n] |= (u32)val;
    } else {
        g->dist_iactiver[n] &= ~(u32)val;
    }
out:
    vgic_dist_unlock(g, flags);
}

#define GICR_SGI 0x10000u

static u64 redist_mmio_read_locked(struct vgic *g, u32 frame, u32 off, u32 size)
{
    if (frame >= g->nframes || size == 0u || size > 8u)
        return 0;
    if (off == 0xFFE8u)
        return 0x30u;
    /* Use the frame index as Aff0 and set Last only on the final frame. */
    if (off == 0x008u) {
        u64 t = ((u64)frame << 32) |
                (frame + 1u >= g->nframes ? 0x10u : 0x0u);

        if (size == 8u)
            return t;
        return word_read((u32)t, off, size);
    }
    if (off == 0x004u)
        return word_read(0x45533000u, off, size);
    if (off == 0x000u)
        return word_read(g->rd_ctlr[frame], off, size);
    if (off == 0x014u)
        return word_read(g->rd_waker[frame], off, size);
    if (off >= GICR_SGI + 0x400u &&
        off < GICR_SGI + 0x400u + VGIC_SGI_BYTES &&
        size <= 4u &&
        size <= (GICR_SGI + 0x400u + VGIC_SGI_BYTES) - off)
        return bytes_read(g->sgi_ipriorityr[frame],
                          off - (GICR_SGI + 0x400u), size);
    if (off >= GICR_SGI && (off & 3UL) == 0 && size <= 4u) {
        u32 so = off - GICR_SGI;

        if (so == 0x080u)
            return word_read(g->sgi_igroupr0[frame], so, size);
        if (so == 0x100u || so == 0x180u)
            return word_read(g->sgi_isenabler0[frame], so, size);
        if (so == 0x200u || so == 0x280u)
            return word_read(g->sgi_ipendr0[frame], so, size);
        if (so == 0x300u || so == 0x380u)
            return word_read(g->sgi_iactiver0[frame], so, size);
        if (so == 0xC00u)
            return word_read(g->sgi_icfgr0[frame], so, size);
        if (so == 0xC04u)
            return word_read(g->sgi_icfgr1[frame], so, size);
    }
    return 0;
}

u64 vgic_redist_mmio_read(struct vgic *g, u32 frame, u32 off, u32 size)
{
    u64 flags = vgic_dist_lock(g);
    u64 result = redist_mmio_read_locked(g, frame, off, size);

    vgic_dist_unlock(g, flags);
    return result;
}

static void redist_mmio_write_locked(struct vgic *g, u32 frame, u32 off, u64 val,
                             u32 size)
{
    u32 v = (u32)val;

    if (frame >= g->nframes || size == 0u || size > 8u)
        return;
    if (off == 0x000u) {
        word_write(&g->rd_ctlr[frame], off, size, val & 1);
        return;
    }
    if (off == 0x014u) {
        word_write(&g->rd_waker[frame], off, size, val);
        return;
    }
    if (off >= GICR_SGI + 0x400u &&
        off < GICR_SGI + 0x400u + VGIC_SGI_BYTES &&
        size <= 4u &&
        size <= (GICR_SGI + 0x400u + VGIC_SGI_BYTES) - off) {
        bytes_write(g->sgi_ipriorityr[frame],
                    off - (GICR_SGI + 0x400u), size, val);
        return;
    }
    if (off >= GICR_SGI && (off & 3UL) == 0 && size <= 4u) {
        u32 so = off - GICR_SGI;

        if (so == 0x080u)
            word_write(&g->sgi_igroupr0[frame], so, size, val);
        else if (so == 0x100u)
            g->sgi_isenabler0[frame] |= v;
        else if (so == 0x180u)
            g->sgi_isenabler0[frame] &= ~v;
        else if (so == 0x200u)
            g->sgi_ipendr0[frame] |= v;
        else if (so == 0x280u)
            g->sgi_ipendr0[frame] &= ~v;
        else if (so == 0x300u)
            g->sgi_iactiver0[frame] |= v;
        else if (so == 0x380u)
            g->sgi_iactiver0[frame] &= ~v;
        else if (so == 0xC00u)
            word_write(&g->sgi_icfgr0[frame], so, size, val);
        else if (so == 0xC04u)
            word_write(&g->sgi_icfgr1[frame], so, size, val);
        return;
    }
}

void vgic_redist_mmio_write(struct vgic *g, u32 frame, u32 off, u64 val,
                             u32 size)
{
    u64 flags = vgic_dist_lock(g);
    redist_mmio_write_locked(g, frame, off, val, size);

    vgic_dist_unlock(g, flags);
}

bool vgic_spi_enabled(struct vgic *g, u32 intid)
{
    u32 idx = intid - 32u;

    if (intid < 32u || intid >= VGIC_MAX_INTID)
        return false;
    u64 flags = vgic_dist_lock(g);
    bool result = (g->dist_isenabler[idx >> 5] >> (idx & 0x1Fu)) & 1u;

    vgic_dist_unlock(g, flags);
    return result;
}

u8 vgic_spi_prio(struct vgic *g, u32 intid)
{
    if (intid < 32u || intid >= VGIC_MAX_INTID)
        return 0u;
    u64 flags = vgic_dist_lock(g);
    u8 result = g->dist_ipriorityr[intid - 32u];

    vgic_dist_unlock(g, flags);
    return result;
}

static u32 spi_target_locked(const struct vgic *g, u32 idx)
{
    u64 r = g->dist_irouter[idx];
    u32 aff0;

    if (r & GICD_IROUTER_IRM)
        return 0u;
    aff0 = (u32)(r & 0xFFu);
    return aff0 < g->nframes ? aff0 : 0u;
}

u32 vgic_spi_target(struct vgic *g, u32 intid)
{
    if (intid < 32u || intid >= VGIC_MAX_INTID)
        return 0u;
    u64 flags = vgic_dist_lock(g);
    u32 result = spi_target_locked(g, intid - 32u);

    vgic_dist_unlock(g, flags);
    return result;
}

bool vgic_spi_take(struct vgic *g, u32 frame, u32 *intid, u8 *prio)
{
    u64 flags;
    u32 w;

    if (frame >= g->nframes)
        return false;
    flags = vgic_dist_lock(g);
    if ((g->dist_ctlr & 3u) == 0u) {
        vgic_dist_unlock(g, flags);
        return false;
    }
    for (w = 0; w < VGIC_SPI_WORDS; w++) {
        u32 pend = g->dist_ipendr[w] & g->dist_isenabler[w];

        while (pend) {
            u32 bit = (u32)__builtin_ctz(pend);
            u32 idx = (w << 5) + bit;

            pend &= ~(1u << bit);
            if (spi_target_locked(g, idx) != frame)
                continue;
            g->dist_ipendr[w] &= ~(1u << bit);
            if (intid)
                *intid = 32u + idx;
            if (prio)
                *prio = g->dist_ipriorityr[idx];
            vgic_dist_unlock(g, flags);
            return true;
        }
    }
    vgic_dist_unlock(g, flags);
    return false;
}

bool vgic_spi_take_any(struct vgic *g, u32 *intid, u8 *prio, u32 *target)
{
    u64 flags;
    u32 w;

    flags = vgic_dist_lock(g);
    if ((g->dist_ctlr & 3u) == 0u) {
        vgic_dist_unlock(g, flags);
        return false;
    }
    for (w = 0; w < VGIC_SPI_WORDS; w++) {
        u32 pend = g->dist_ipendr[w] & g->dist_isenabler[w];

        if (!pend)
            continue;
        {
            u32 bit = (u32)__builtin_ctz(pend);
            u32 idx = (w << 5) + bit;

            g->dist_ipendr[w] &= ~(1u << bit);
            if (intid)
                *intid = 32u + idx;
            if (prio)
                *prio = g->dist_ipriorityr[idx];
            if (target)
                *target = spi_target_locked(g, idx);
            vgic_dist_unlock(g, flags);
            return true;
        }
    }
    vgic_dist_unlock(g, flags);
    return false;
}

static bool spi_pending_for_locked(const struct vgic *g, u32 frame)
{
    u32 w;

    if (frame >= g->nframes || (g->dist_ctlr & 3u) == 0u)
        return false;
    for (w = 0; w < VGIC_SPI_WORDS; w++) {
        u32 pend = g->dist_ipendr[w] & g->dist_isenabler[w];

        while (pend) {
            u32 bit = (u32)__builtin_ctz(pend);
            u32 idx = (w << 5) + bit;

            pend &= ~(1u << bit);
            if (spi_target_locked(g, idx) == frame)
                return true;
        }
    }
    return false;
}

bool vgic_spi_pending_for(struct vgic *g, u32 frame)
{
    u64 flags = vgic_dist_lock(g);
    bool result = spi_pending_for_locked(g, frame);

    vgic_dist_unlock(g, flags);
    return result;
}

bool vgic_ppi_enabled(struct vgic *g, u32 intid)
{
    if (intid >= 32u)
        return false;
    u64 flags = vgic_dist_lock(g);
    bool result = (g->sgi_isenabler0[0] >> intid) & 1u;

    vgic_dist_unlock(g, flags);
    return result;
}

u8 vgic_ppi_prio(struct vgic *g, u32 intid)
{
    if (intid >= 32u)
        return 0u;
    u64 flags = vgic_dist_lock(g);
    u8 result = g->sgi_ipriorityr[0][intid];

    vgic_dist_unlock(g, flags);
    return result;
}

u32 vgic_sgi1r_write(struct vgic *g, u64 val)
{
    u32 intid = (u32)((val >> 24) & 0xFu);
    u32 list = (u32)(val & 0xFFFFu);
    int irm = (int)((val >> 40) & 1u);
    u32 hits = 0, f;
    u64 flags = vgic_dist_lock(g);

    for (f = 0; f < g->nframes; f++) {
        if (irm || ((list >> f) & 1u)) {
            g->sgi_ipendr0[f] |= 1u << intid;
            hits |= 1u << f;
        }
    }
    vgic_dist_unlock(g, flags);
    return hits;
}

static bool sgi_take_locked(struct vgic *g, u32 frame, u32 *intid, u8 *prio)
{
    u32 pend, i;

    if (frame >= g->nframes)
        return false;
    pend = g->sgi_ipendr0[frame] & g->sgi_isenabler0[frame]
           & 0xFFFFu;
    if (!pend)
        return false;
    i = (u32)__builtin_ctz(pend);
    g->sgi_ipendr0[frame] &= ~(1u << i);
    if (intid)
        *intid = i;
    if (prio)
        *prio = g->sgi_ipriorityr[frame][i];
    return true;
}

bool vgic_sgi_take(struct vgic *g, u32 frame, u32 *intid, u8 *prio)
{
    u64 flags = vgic_dist_lock(g);
    bool result = sgi_take_locked(g, frame, intid, prio);

    vgic_dist_unlock(g, flags);
    return result;
}

/* Recheck enabled SGIs before parking to catch concurrent sends. */
bool vgic_sgi_pending(struct vgic *g, u32 frame)
{
    if (frame >= g->nframes)
        return false;
    u64 flags = vgic_dist_lock(g);
    bool result = (g->sgi_ipendr0[frame] & g->sgi_isenabler0[frame] & 0xFFFFu)
           != 0u;

    vgic_dist_unlock(g, flags);
    return result;
}
