/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_GICV3_H
#define ESHINE_GICV3_H

#include "kernel/include/types.h"
#include "platform/platform.h"
#include <stdbool.h>

#define GICD_BASE       PLAT_GICD_BASE
#define GICR_RD_BASE    PLAT_GICR_RD_BASE
#define GICR_SGI_OFFSET PLAT_GICR_SGI_OFFSET
#define GICR_STRIDE     PLAT_GICR_STRIDE

#define GIC_PPI_HPTIMER 26UL
#define GIC_PPI_VTIMER  27UL
#define GIC_SPI_UART     33UL
#define GIC_SPI_VIRTIO   35UL
#define GIC_SPI_VNET     36UL
#define GIC_SPI_EXT      37UL
void vgic_route_ext(bool pending);
#define IAR_SPURIOUS    1023UL

/* Keep IRQs routed to EL2 when returning to the host. */
#define HCR_EL2_HOST 0x10UL

void gicv3_init(void);
u64  gicr_for_cpu(u32 cpu);
u32  gic_vif_lrs(void);
void gicv3_secondary_init(u32 cpu);
u64  gicv3_claim(void);
void gicv3_eoi_dir(u64 intid);
void gicv3_eoi_drop(u64 intid);
u64  vgic_make_vtimer_lr(u8 prio);
void vgic_enable(void);
void vgic_inject_vtimer(u8 prio);
bool vtimer_inflight(void);
void vgic_inject_uart(void);
void vgic_inject_sgi(u32 intid, u8 prio);
void vgic_inject_virtio(void);
void vgic_inject_vnet(void);
void vgic_wake_waiter(void);

#endif /* ESHINE_GICV3_H */
