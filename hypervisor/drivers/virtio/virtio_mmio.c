/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "drivers/include/virtio.h"

/* Callers hold the device lock. Notifications, reset and configuration
 * space have device-specific side effects and stay in the device driver.
 */
u64 virtio_regs_read(const struct virtio_regs *r, const struct virtq_state *vq,
                     struct virtio_caps caps, u64 off)
{
    u32 sel = r->queue_sel;

    switch (off) {
    case VIRTIO_REG_MAGIC:
        return 0x74726976UL;
    case VIRTIO_REG_VERSION:
        return 1UL;
    case VIRTIO_REG_DEVICE_ID:
        return caps.device_id;
    case VIRTIO_REG_VENDOR_ID:
        return 0x4553UL;
    case VIRTIO_REG_DEV_FEATURES:
        return r->dev_feat_sel ? 0u : caps.features;
    case VIRTIO_REG_DEV_FEAT_SEL:
        return r->dev_feat_sel;
    case VIRTIO_REG_DRV_FEAT_SEL:
        return r->drv_feat_sel;
    case VIRTIO_REG_QUEUE_SEL:
        return sel;
    case VIRTIO_REG_QUEUE_NUM_MAX:
        return sel < caps.queues ? caps.queue_max : 0u;
    case VIRTIO_REG_QUEUE_PFN:
        return sel < caps.queues ? vq[sel].pfn : 0u;
    case VIRTIO_REG_INT_STATUS:
        return r->int_pend & 1u;
    case VIRTIO_REG_STATUS:
        return r->status;
    case VIRTIO_REG_QUEUE_ALIGN:
        return r->queue_align;
    default:
        return 0;
    }
}

void virtio_regs_write(struct virtio_regs *r, struct virtq_state *vq,
                       struct virtio_caps caps, u64 off, u64 val)
{
    u32 sel = r->queue_sel;
    u32 value = (u32)val;

    switch (off) {
    case VIRTIO_REG_DEV_FEAT_SEL:
        r->dev_feat_sel = value;
        break;
    case VIRTIO_REG_DRV_FEAT_SEL:
        r->drv_feat_sel = value;
        break;
    case VIRTIO_REG_DRV_FEATURES:
        if (!r->drv_feat_sel)
            r->drv_features = value & caps.features;
        break;
    case VIRTIO_REG_QUEUE_SEL:
        r->queue_sel = value;
        break;
    case VIRTIO_REG_QUEUE_NUM:
        if (sel < caps.queues && virtq_size_valid(value, caps.queue_max))
            vq[sel].num = value;
        else
            r->status |= VIRTIO_STATUS_FAILED;
        break;
    case VIRTIO_REG_QUEUE_ALIGN:
        if (value == VIRTQ_PAGE_SIZE)
            r->queue_align = value;
        else
            r->status |= VIRTIO_STATUS_FAILED;
        break;
    case VIRTIO_REG_QUEUE_PFN:
        if (sel < caps.queues) {
            vq[sel].pfn = value;
            vq[sel].last_avail = 0;
        }
        break;
    case VIRTIO_REG_INT_ACK:
        r->int_pend &= ~(value & 1u);
        break;
    }
}
