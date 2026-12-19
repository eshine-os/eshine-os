/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */

#include "drivers/include/vgic.h"
#include "drivers/include/gicv3.h"
#include "kernel/include/vm.h"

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

    g->nframes = nframes > VGIC_MAX_FRAMES ? VGIC_MAX_FRAMES
                                           : (nframes ? nframes : 1u);
    g->dist_ctlr = 0;
    for (i = 0; i < VGIC_SPI_WORDS; i++) {
        g->dist_igroupr[i] = 0;
        g->dist_isenabler[i] = 0;
        g->dist_ipendr[i] = 0;
        g->dist_iactiver[i] = 0;
        g->dist_icfgr[i] = 0;
    }
    for (i = 0; i < sizeof(g->dist_ipriorityr); i++)
        g->dist_ipriorityr[i] = 0;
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
    u32 base, n;

    if (off == 0xFFE8u)
        return 0x30u;
    if (off == 0x004u)                  /* Report one bank of SPIs. */
        return word_read(0x1u, off, size);
    if (off == 0x008u)
        return word_read(0x45533000u, off, size);
    if (off == 0x000u)
        return word_read(g->dist_ctlr, off, size);
    if (off >= 0x400u && off + size <= 0x400u + sizeof(g->dist_ipriorityr))
        return bytes_read(g->dist_ipriorityr, off - 0x400u, size);
    if (off >= 0xC00u && (off & 3UL) == 0) {
        n = (off - 0xC00u) >> 2;
        if (n < VGIC_SPI_WORDS)
            return word_read(g->dist_icfgr[n], off, size);
        return 0;
    }
    base = dist_family_base(off);
    if (base == 0xFFFFFFFFu || (off & 3UL) != 0)
        return 0;
    /* The redistributor handles INTIDs 0 through 31. */
    n = (off - base) >> 2;
    if (n == 0u)
        return 0;
    n -= 1u;
    if (n >= VGIC_SPI_WORDS)
        return 0;
    switch (base) {
    case 0x080u:
        return word_read(g->dist_igroupr[n], off, size);
    case 0x100u:
    case 0x180u:
        return word_read(g->dist_isenabler[n], off, size);
    case 0x200u:
    case 0x280u:
        return word_read(g->dist_ipendr[n], off, size);
    default:
        return word_read(g->dist_iactiver[n], off, size);
    }
}

void vgic_dist_mmio_write(struct vgic *g, u32 off, u64 val, u32 size)
{
    u32 base, n;

    if (off == 0x000u) {
        word_write(&g->dist_ctlr, off, size, val & 1);
        return;
    }
    if (off == 0xF00u) {
        u32 v = (u32)val;
        u32 intid = v & 0xFu;
        u32 tlf = (v >> 24) & 3u;
        u32 list = (v >> 16) & 0xFFu;
        u32 f;

        for (f = 0; f < g->nframes; f++) {
            int hit = (tlf == 0u && ((list >> f) & 1u)) ||
                     (tlf == 1u) || (tlf == 2u && 0);

            if (tlf == 1u)
                hit = 1;
            if (tlf == 2u)
                hit = 0;
            if (hit)
                g->sgi_ipendr0[f] |= 1u << intid;
        }
        return;
    }
    if (off >= 0x400u && off + size <= 0x400u + sizeof(g->dist_ipriorityr)) {
        bytes_write(g->dist_ipriorityr, off - 0x400u, size, val);
        return;
    }
    if (off >= 0xC00u && (off & 3UL) == 0) {
        n = (off - 0xC00u) >> 2;
        if (n < VGIC_SPI_WORDS)
            word_write(&g->dist_icfgr[n], off, size, val);
        return;
    }
    base = dist_family_base(off);
    if (base == 0xFFFFFFFFu || (off & 3UL) != 0)
        return;
    n = (off - base) >> 2;
    if (n == 0u)
        return;
    n -= 1u;
    if (n >= VGIC_SPI_WORDS)
        return;
    if (base == 0x080u) {
        word_write(&g->dist_igroupr[n], off, size, val);
        return;
    }
    if (base == 0x100u) {
        g->dist_isenabler[n] |= (u32)val;
        return;
    }
    if (base == 0x180u) {
        g->dist_isenabler[n] &= ~(u32)val;
        return;
    }
    if (base == 0x200u) {
        g->dist_ipendr[n] |= (u32)val;
        return;
    }
    if (base == 0x280u) {
        g->dist_ipendr[n] &= ~(u32)val;
        return;
    }
    if (base == 0x300u) {
        g->dist_iactiver[n] |= (u32)val;
        return;
    }
    g->dist_iactiver[n] &= ~(u32)val;
}

#define GICR_SGI 0x10000u

u64 vgic_redist_mmio_read(struct vgic *g, u32 frame, u32 off, u32 size)
{
    if (frame >= g->nframes)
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
        off + size <= GICR_SGI + 0x400u + sizeof(g->sgi_ipriorityr[frame]))
        return bytes_read(g->sgi_ipriorityr[frame],
                          off - (GICR_SGI + 0x400u), size);
    if (off >= GICR_SGI && (off & 3UL) == 0) {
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

void vgic_redist_mmio_write(struct vgic *g, u32 frame, u32 off, u64 val,
                             u32 size)
{
    u32 v = (u32)val;

    if (frame >= g->nframes)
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
        off + size <= GICR_SGI + 0x400u + sizeof(g->sgi_ipriorityr[frame])) {
        bytes_write(g->sgi_ipriorityr[frame],
                    off - (GICR_SGI + 0x400u), size, val);
        return;
    }
    if (off >= GICR_SGI && (off & 3UL) == 0) {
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

bool vgic_spi_enabled(const struct vgic *g, u32 intid)
{
    u32 idx = intid - 32u;

    if (intid < 32u || intid >= 32u + 32u * VGIC_SPI_WORDS)
        return false;
    return (g->dist_isenabler[idx >> 5] >> (idx & 0x1Fu)) & 1u;
}

bool vgic_ppi_enabled(const struct vgic *g, u32 intid)
{
    if (intid >= 32u)
        return false;
    return (g->sgi_isenabler0[0] >> intid) & 1u;
}

u8 vgic_ppi_prio(const struct vgic *g, u32 intid)
{
    if (intid >= 32u)
        return 0u;
    return g->sgi_ipriorityr[0][intid];
}

u32 vgic_sgi1r_write(struct vgic *g, u64 val)
{
    u32 intid = (u32)((val >> 24) & 0xFu);
    u32 list = (u32)(val & 0xFFFFu);
    int irm = (int)((val >> 40) & 1u);
    u32 hits = 0, f;

    for (f = 0; f < g->nframes; f++) {
        if (irm || ((list >> f) & 1u)) {
            g->sgi_ipendr0[f] |= 1u << intid;
            hits |= 1u << f;
        }
    }
    return hits;
}

/* The vCPU pump polls this slot before entry and while the guest waits.
 * SGIs retain priority over the external SPI on the shared list register. */
static bool ext_pending(const struct vgic *g, u32 frame)
{
    if (frame || !vgic_spi_enabled(g, GIC_SPI_EXT))
        return false;
    struct eshine_vm *owner = vm_of_vcpu(vm_vcpu(2));
    return g == &owner->vgic && virtio_ext_pending(owner);
}

bool vgic_sgi_take(struct vgic *g, u32 frame, u32 *intid, u8 *prio)
{
    u32 pend, i;

    if (frame >= g->nframes)
        return false;
    pend = g->sgi_ipendr0[frame] & g->sgi_isenabler0[frame]
           & 0xFFFFu;
    if (!pend) {
        vgic_route_ext(ext_pending(g, frame));
        return false;
    }
    i = (u32)__builtin_ctz(pend);
    g->sgi_ipendr0[frame] &= ~(1u << i);
    if (intid)
        *intid = i;
    if (prio)
        *prio = g->sgi_ipriorityr[frame][i];
    return true;
}

/* Recheck enabled SGIs before parking to catch concurrent sends. */
bool vgic_sgi_pending(const struct vgic *g, u32 frame)
{
    if (frame >= g->nframes)
        return false;
    return (g->sgi_ipendr0[frame] & g->sgi_isenabler0[frame] & 0xFFFFu)
           != 0u || ext_pending(g, frame);
}
