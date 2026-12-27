/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_GICV3_H
#define ESHINE_GICV3_H

#include "kernel/include/types.h"
#include "platform/platform.h"
#include "drivers/include/vgic_ctx.h"
#include <stdbool.h>

#define GICD_BASE       PLAT_GICD_BASE
#define GICR_RD_BASE    PLAT_GICR_RD_BASE
#define GICR_SGI_OFFSET PLAT_GICR_SGI_OFFSET
#define GICR_STRIDE     PLAT_GICR_STRIDE

#define GIC_SGI_WAKE    0UL

#define GIC_PPI_MI      25UL
#define GIC_PPI_HPTIMER 26UL
#define GIC_PPI_VTIMER  27UL
#define GIC_SPI_UART     33UL
#define GIC_SPI_VIRTIO   35UL
#define GIC_SPI_VNET     36UL
#define GIC_SPI_EXT      37UL
#define GIC_SPI_VRNG     38UL
#define GIC_SPI_VCON     39UL
#define GIC_SPI_VSOCK    40UL
void vgic_route_ext(bool pending);
#define IAR_SPURIOUS    1023UL

/* Keep IRQs routed to EL2 when returning to the host. */
#define HCR_EL2_HOST 0x10UL

struct vcpu;

void gicv3_init(void);
u64  gicr_for_cpu(u32 cpu);
u64  gic_vif_vtr(void);
u32  gic_vif_lrs(void);
u32  gic_vif_pre_bits(void);
u32  gic_vif_pri_bits(void);
u32  gic_vif_aprs(void);
void gicv3_secondary_init(u32 cpu);
u64  gicv3_claim(void);
bool gicv3_quiesce_spi(u32 intid);
void gicv3_eoi_dir(u64 intid);
void gicv3_eoi_drop(u64 intid);
void gicv3_send_sgi(u32 cpu, u32 sgi);

u64  vgic_read_lr(u32 idx);
void vgic_write_lr(u32 idx, u64 val);
u32  vgic_read_ap0r(u32 idx);
void vgic_write_ap0r(u32 idx, u32 val);
u32  vgic_read_ap1r(u32 idx);
void vgic_write_ap1r(u32 idx, u32 val);
u64  vgic_read_hcr(void);
void vgic_write_hcr(u64 val);
u64  vgic_read_misr(void);
void vgic_mi_disarm(void);

void vgic_vcpu_reset(struct vcpu *v);
void vgic_vcpu_load(struct vcpu *v);
void vgic_vcpu_save(struct vcpu *v);
void vgic_vcpu_inject_lr(struct vcpu *v, u64 lr);
void vgic_vcpu_inject_spi(struct vcpu *v, u32 intid, u8 prio);
void vgic_handle_mi(struct vcpu *v);
bool vgic_vcpu_has_pending(struct vcpu *v);
bool vgic_vcpu_vtimer_inflight(struct vcpu *v);
void vgic_dump_stats(void);

u64  vgic_make_vtimer_lr(u8 prio);
void vgic_enable(void);
void vgic_inject_vtimer(u8 prio);
bool vtimer_inflight(void);
void vgic_inject_uart(void);
void vgic_inject_sgi(u32 intid, u8 prio);
void vgic_inject_virtio(void);
void vgic_inject_vnet(void);
void vgic_inject_virtio_spi(u32 intid);
void vgic_wake_waiter(void);

#endif /* ESHINE_GICV3_H */
