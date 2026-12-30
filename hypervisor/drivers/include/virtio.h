/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_VIRTIO_H
#define ESHINE_VIRTIO_H

#include <stdbool.h>

#include "kernel/include/types.h"
#include "platform/platform.h"
#include "drivers/include/virtio_latency.h"
#include "drivers/include/virtio_vq.h"

struct eshine_vm;

#define VIRTIO_BASE       PLAT_GUEST_VIRTIO_BLK_IPA
#define VIRTIO_SECTORS    128UL
#define VIRTIO_QUEUE_MAX  8UL

#define VIRTIO_REG_MAGIC          0x00UL
#define VIRTIO_REG_VERSION       0x04UL
#define VIRTIO_REG_DEVICE_ID      0x08UL
#define VIRTIO_REG_VENDOR_ID      0x0CUL
#define VIRTIO_REG_DEV_FEATURES   0x10UL
#define VIRTIO_REG_DEV_FEAT_SEL   0x14UL
#define VIRTIO_REG_DRV_FEATURES   0x20UL
#define VIRTIO_REG_DRV_FEAT_SEL   0x24UL
#define VIRTIO_REG_QUEUE_SEL      0x30UL
#define VIRTIO_REG_QUEUE_NUM_MAX  0x34UL
#define VIRTIO_REG_QUEUE_NUM      0x38UL
#define VIRTIO_REG_QUEUE_ALIGN    0x3CUL
#define VIRTIO_REG_QUEUE_PFN      0x40UL
#define VIRTIO_REG_CONFIG         0x100UL
#define VIRTIO_REG_QUEUE_NOTIFY   0x50UL
#define VIRTIO_REG_INT_STATUS     0x60UL
#define VIRTIO_REG_INT_ACK        0x64UL
#define VIRTIO_REG_STATUS         0x70UL

#define VIRTIO_STATUS_ACKNOWLEDGE  0x01u
#define VIRTIO_STATUS_DRIVER      0x02u
#define VIRTIO_STATUS_DRIVER_OK   0x04u
#define VIRTIO_STATUS_FAILED      0x80u

static inline bool virtio_ready(u32 status)
{
    return (status & (VIRTIO_STATUS_DRIVER_OK | VIRTIO_STATUS_FAILED)) ==
           VIRTIO_STATUS_DRIVER_OK;
}

/* Only a device reset may clear a latched failure. */
static inline u32 virtio_status_write(u32 old, u64 value)
{
    return value ? (old & VIRTIO_STATUS_FAILED) | ((u32)value & 0xffu) : 0;
}

struct virtio_regs {
    u32 status;
    u32 dev_feat_sel, drv_feat_sel;
    u32 drv_features;
    u32 queue_align, queue_sel;
    u32 int_pend;
};

struct virtio_caps {
    u32 device_id, features, queues, queue_max;
};

u64 virtio_regs_read(const struct virtio_regs *r, const struct virtq_state *vq,
                     struct virtio_caps caps, u64 off);
void virtio_regs_write(struct virtio_regs *r, struct virtq_state *vq,
                       struct virtio_caps caps, u64 off, u64 val);

struct virtio_mmio {
    struct virtio_regs regs;
    struct virtq_state vq;
};

void virtio_mmio_write(struct eshine_vm *vm, u32 vmid, u64 off, u64 val);
u64  virtio_mmio_read(struct eshine_vm *vm, u32 vmid, u64 off);
bool virtio_irq_ready(const struct eshine_vm *vm);
const struct virtio_lat_stats *virtio_blk_lat_stats(void);
void virtio_lat_dump(void);

#define VIRTIO_EXT_BASE (VIRTIO_NET_BASE + 0x1000UL)
bool virtio_ext_pending(struct eshine_vm *vm);
u64 virtio_ext_mmio(struct eshine_vm *vm, u64 off, bool write, u64 val);

#define VIRTIO_NET_BASE   PLAT_GUEST_VIRTIO_NET_IPA
#define VIRTIO_NET_F_MAC  (1UL << 5)
#define VIRTIO_NET_QUEUE_MAX 32UL          /* Allows a full Linux TX chain. */
#define VIRTIO_NET_QUEUES 2UL
#define VIRTIO_NET_RX     0UL
#define VIRTIO_NET_TX     1UL
/* Legacy network header without merged receive buffers. */
#define VIRTIO_NET_HDR    10UL

struct virtio_net {
    bool attached;                      /* Lifecycle state, not guest status. */
    struct virtio_regs regs;
    struct virtq_state vq[VIRTIO_NET_QUEUES];
};

void virtio_net_mmio_write(struct eshine_vm *vm, u32 vmid, u64 off, u64 val);
u64  virtio_net_mmio_read(struct eshine_vm *vm, u32 vmid, u64 off);
void virtio_net_set_link(bool enabled);
bool virtio_net_attach(struct eshine_vm *vm);
void virtio_net_reset(struct eshine_vm *vm);
bool virtio_net_irq_ready(const struct eshine_vm *vm);

void virtio_ext_selftest(void);

#endif /* ESHINE_VIRTIO_H */
