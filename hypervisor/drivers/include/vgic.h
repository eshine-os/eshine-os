/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_VGIC_H
#define ESHINE_VGIC_H

#include <stdbool.h>
#include "kernel/include/types.h"

#ifndef VGIC_SPI_WORDS
#define VGIC_SPI_WORDS 4u
#endif
#define VGIC_SPI_COUNT (32u * VGIC_SPI_WORDS)
#define VGIC_MAX_INTID (32u + VGIC_SPI_COUNT)
#define VGIC_SGI_BYTES 32u

#define VGIC_MAX_FRAMES 2u
#define VGIC_MAX_LRS    16u
#define VGIC_PEND_Q_CAP 64u

_Static_assert(VGIC_SPI_WORDS >= 4u && VGIC_SPI_WORDS <= 30u,
               "VGIC_SPI_WORDS must cover 128..960 SPIs");
_Static_assert((VGIC_PEND_Q_CAP & (VGIC_PEND_Q_CAP - 1u)) == 0u,
               "VGIC_PEND_Q_CAP must be a power of two");

struct vgic {
    volatile u64 lock;
    u32 dist_ctlr;
    u32 dist_igroupr[VGIC_SPI_WORDS];
    u32 dist_isenabler[VGIC_SPI_WORDS];
    u32 dist_ipendr[VGIC_SPI_WORDS];
    u32 dist_iactiver[VGIC_SPI_WORDS];
    u8  dist_ipriorityr[VGIC_SPI_COUNT];
    u32 dist_icfgr[2u * VGIC_SPI_WORDS];
    u64 dist_irouter[VGIC_SPI_COUNT];
    /* Each vCPU has one RD frame followed by its SGI frame. */
    u32 nframes;
    u32 rd_ctlr[VGIC_MAX_FRAMES];
    u32 rd_waker[VGIC_MAX_FRAMES];
    u32 sgi_igroupr0[VGIC_MAX_FRAMES];
    u32 sgi_isenabler0[VGIC_MAX_FRAMES];
    u32 sgi_ipendr0[VGIC_MAX_FRAMES];
    u32 sgi_iactiver0[VGIC_MAX_FRAMES];
    u8  sgi_ipriorityr[VGIC_MAX_FRAMES][VGIC_SGI_BYTES];
    u32 sgi_icfgr0[VGIC_MAX_FRAMES];
    /* Two bits per PPI. INTID 27 is level-triggered. */
    u32 sgi_icfgr1[VGIC_MAX_FRAMES];
};

void vgic_reset(struct vgic *g, u32 nframes);
u64  vgic_dist_mmio_read(struct vgic *g, u32 off, u32 size);
void vgic_dist_mmio_write(struct vgic *g, u32 off, u64 val, u32 size);
u64  vgic_redist_mmio_read(struct vgic *g, u32 frame, u32 off, u32 size);
void vgic_redist_mmio_write(struct vgic *g, u32 frame, u32 off, u64 val,
                            u32 size);

bool vgic_spi_enabled(const struct vgic *g, u32 intid);
u8   vgic_spi_prio(const struct vgic *g, u32 intid);
u32  vgic_spi_target(const struct vgic *g, u32 intid);
bool vgic_spi_take(struct vgic *g, u32 frame, u32 *intid, u8 *prio);
bool vgic_spi_take_any(struct vgic *g, u32 *intid, u8 *prio, u32 *target);
bool vgic_spi_pending_for(const struct vgic *g, u32 frame);

bool vgic_ppi_enabled(const struct vgic *g, u32 intid);
u8   vgic_ppi_prio(const struct vgic *g, u32 intid);

bool vgic_sgi_take(struct vgic *g, u32 frame, u32 *intid, u8 *prio);
u32  vgic_sgi1r_write(struct vgic *g, u64 val);
bool vgic_sgi_pending(const struct vgic *g, u32 frame);

#endif /* ESHINE_VGIC_H */
