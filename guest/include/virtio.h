/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#ifndef GUEST_VIRTIO_H
#define GUEST_VIRTIO_H

#include "ipa.h"
#include "mmio.h"

typedef unsigned long long u64;
typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;

#define VIRTIO_BASE PLAT_GUEST_VIRTIO_BLK_IPA

#define VR_MAGIC          0x00u
#define VR_VERSION        0x04u
#define VR_DEVICE_ID      0x08u
#define VR_DRV_FEATURES   0x20u
#define VR_QUEUE_NUM      0x38u
#define VR_QUEUE_ALIGN    0x3Cu
#define VR_QUEUE_PFN      0x40u
#define VR_QUEUE_NOTIFY   0x50u
#define VR_INT_STATUS     0x60u
#define VR_INT_ACK        0x64u
#define VR_STATUS         0x70u

#define VIRTIO_MAGIC     0x74726976u
#define VIRTIO_VERSION   1u
#define VIRTIO_DEVID_BLK 2u

#define ST_ACKNOWLEDGE 0x01u
#define ST_DRIVER     0x02u
#define ST_DRIVER_OK  0x04u

#define VIRTQ_F_NEXT   0x01u

static inline u32 vr_read(unsigned long off)
{
    return mmio_read32(VIRTIO_BASE + off);
}

static inline void vr_write(unsigned long off, u32 v)
{
    mmio_write32(VIRTIO_BASE + off, v);
}

#define VRING_NUM 8u
#define VRING_MASK (VRING_NUM - 1u)

struct vq_desc {
    u64 addr;
    u32 len;
    u16 flags;
    u16 next;
};

struct vq_avail {
    u16 flags;
    u16 idx;
    u16 ring[VRING_NUM];
    u16 used_event;
};

struct vq_used {
    u16 flags;
    u16 idx;
    struct { u32 id; u32 len; } e[VRING_NUM];
    u16 avail_event;
};

/* One serialized caller per guest. The wait callback owns its clock. */
int virtio_blk_init(void);
int virtio_blk_rw(u32 type, u64 sector, void *buf, u64 timeout);
int guest_blk_wait(const volatile unsigned int *done, u64 timeout);
void virtio_isr(void);

#endif /* GUEST_VIRTIO_H */
