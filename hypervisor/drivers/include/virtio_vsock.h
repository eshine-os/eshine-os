/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_VIRTIO_VSOCK_H
#define ESHINE_VIRTIO_VSOCK_H

#include <stdbool.h>
#include "drivers/include/virtio_latency.h"
#include "drivers/include/virtio_vq.h"
#include "kernel/include/types.h"
#include "platform/platform.h"

struct eshine_vm;

#define VIRTIO_VSOCK_BASE         PLAT_GUEST_VIRTIO_VSOCK_IPA
#define VIRTIO_VSOCK_DEVICE_ID    19UL
#define VIRTIO_VSOCK_QUEUES       3u     /* 0: RX, 1: TX, 2: event */
#define VIRTIO_VSOCK_QUEUE_MAX    32UL
#define VIRTIO_VSOCK_CID_HOST     2UL
#define VIRTIO_VSOCK_CID_VM(id)   (3UL + (u64)(id))
#define VIRTIO_VSOCK_MAX_PAYLOAD  512u
#define VIRTIO_VSOCK_MAX_CONNS    8u
#define VIRTIO_VSOCK_RXQ_SLOTS    8u

#define VIRTIO_VSOCK_TYPE_STREAM  1u

#define VIRTIO_VSOCK_OP_REQUEST        1u
#define VIRTIO_VSOCK_OP_RESPONSE       2u
#define VIRTIO_VSOCK_OP_RST            3u
#define VIRTIO_VSOCK_OP_SHUTDOWN       4u
#define VIRTIO_VSOCK_OP_RW             5u
#define VIRTIO_VSOCK_OP_CREDIT_UPDATE  6u
#define VIRTIO_VSOCK_OP_CREDIT_REQUEST 7u

struct virtio_vsock_hdr {
    u64 src_cid;
    u64 dst_cid;
    u32 src_port;
    u32 dst_port;
    u32 len;
    u16 type;
    u16 op;
    u32 flags;
    u32 buf_alloc;
    u32 fwd_cnt;
} __attribute__((packed));

struct virtio_vsock_pkt {
    struct virtio_vsock_hdr hdr;
    u8 data[VIRTIO_VSOCK_MAX_PAYLOAD];
};

struct virtio_vsock {
    u32 status;
    u32 dev_feat_sel, drv_feat_sel;
    u32 drv_features;
    u32 queue_align;
    u32 queue_sel;
    u32 int_pend;
    struct virtq_state vq[VIRTIO_VSOCK_QUEUES];
    struct virtio_vsock_pkt rx_fifo[VIRTIO_VSOCK_RXQ_SLOTS];
    u32 rx_head;
    u32 rx_tail;
    u32 rx_count;
    u64 tx_pkts;
    u64 rx_pkts;
    u64 acl_allowed;
    u64 acl_denied;
    u64 bad_desc;
};

bool virtio_vsock_acl_allowed(u64 src_cid, u64 dst_cid, u32 dst_port);
void virtio_vsock_reset(struct eshine_vm *vm);
void virtio_vsock_mmio_write(struct eshine_vm *vm, u32 vmid, u64 off, u64 val);
u64  virtio_vsock_mmio_read(struct eshine_vm *vm, u32 vmid, u64 off);
bool virtio_vsock_irq_ready(const struct eshine_vm *vm);
void virtio_vsock_dump(void);
const struct virtio_lat_stats *virtio_vsock_lat_stats(void);
void virtio_ext_selftest(void);

#endif /* ESHINE_VIRTIO_VSOCK_H */
