/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_VIRTIO_RNG_H
#define ESHINE_VIRTIO_RNG_H

#include <stdbool.h>
#include "drivers/include/virtio_vq.h"
#include "kernel/include/types.h"
#include "platform/platform.h"

struct eshine_vm;

#define VIRTIO_RNG_BASE       PLAT_GUEST_VIRTIO_RNG_IPA
#define VIRTIO_RNG_DEVICE_ID  4UL
#define VIRTIO_RNG_QUEUE_MAX  16UL
#define VIRTIO_RNG_MAX_REQ    4096u

struct virtio_rng {
    u32 status;
    u32 dev_feat_sel, drv_feat_sel;
    u32 drv_features;
    u32 queue_align;
    u32 queue_sel;
    u32 int_pend;
    struct virtq_state vq;
    u64 requests;
    u64 bytes_served;
    u64 bad_desc;
};

void virtio_rng_fill_bytes(u8 *out, u32 len);
void virtio_rng_reset(struct eshine_vm *vm);
void virtio_rng_mmio_write(struct eshine_vm *vm, u32 vmid, u64 off, u64 val);
u64  virtio_rng_mmio_read(struct eshine_vm *vm, u32 vmid, u64 off);
bool virtio_rng_irq_ready(const struct eshine_vm *vm);
void virtio_rng_dump(u32 vmid);

#endif /* ESHINE_VIRTIO_RNG_H */
