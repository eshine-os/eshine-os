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

#define ICH_HCR_EN      (1UL << 0)
#define ICH_HCR_UIE     (1UL << 1)
#define ICH_HCR_LRENPIE (1UL << 2)
#define ICH_HCR_NPIE    (1UL << 3)

#define ICH_MISR_EOI    (1UL << 0)
#define ICH_MISR_U      (1UL << 1)
#define ICH_MISR_LRENP  (1UL << 2)
#define ICH_MISR_NP     (1UL << 3)

#define ICH_VMCR_VENG1  (1UL << 1)
#define ICH_LR_GROUP1   (1UL << 60)
#define ICH_LR_HW       (1UL << 61)
#define ICH_LR_PENDING  (1UL << 62)
#define ICH_LR_ACTIVE   (1UL << 63)
#define ICH_LR_STATE_MASK (3UL << 62)

/* Keep IRQs routed to EL2 when returning to the host. */
#define HCR_EL2_HOST 0x10UL

struct vcpu;

void gicv3_init(void);
u64  gicr_for_cpu(u32 cpu);
u32  gic_vif_lrs(void);
void gicv3_secondary_init(u32 cpu);
u64  gicv3_claim(void);
bool gicv3_quiesce_spi(u32 intid);
void gicv3_eoi_dir(u64 intid);
void gicv3_eoi_drop(u64 intid);
void gicv3_send_sgi(u32 cpu, u32 sgi);

u64  vgic_read_lr(u32 idx);
void vgic_write_lr(u32 idx, u64 val);
u64  vgic_read_hcr(void);
void vgic_write_hcr(u64 val);
u64  vgic_read_misr(void);
void vgic_mi_disarm(void);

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
