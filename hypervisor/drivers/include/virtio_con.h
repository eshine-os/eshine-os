/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_VIRTIO_CON_H
#define ESHINE_VIRTIO_CON_H

#include <stdbool.h>
#include "drivers/include/virtio_vq.h"
#include "kernel/include/types.h"
#include "platform/platform.h"

struct eshine_vm;

#define VIRTIO_CON_BASE         PLAT_GUEST_VIRTIO_CON_IPA
#define VIRTIO_CON_DEVICE_ID    3UL
#define VIRTIO_CON_MAX_PORTS    2u
/* 0: p0 RX, 1: p0 TX, 2: ctrl RX, 3: ctrl TX, 4: p1 RX, 5: p1 TX */
#define VIRTIO_CON_QUEUES       6u
#define VIRTIO_CON_QUEUE_MAX    32UL
#define VIRTIO_CON_BUF_SZ       256u
#define VIRTIO_CON_CTRL_FIFO_SZ 16u

#define VIRTIO_CON_F_SIZE       (1UL << 0)
#define VIRTIO_CON_F_MULTIPORT  (1UL << 1)

#define VIRTIO_CON_DEVICE_READY 0u
#define VIRTIO_CON_PORT_ADD     1u
#define VIRTIO_CON_PORT_REMOVE  2u
#define VIRTIO_CON_PORT_READY   3u
#define VIRTIO_CON_CONSOLE_PORT 4u
#define VIRTIO_CON_RESIZE       5u
#define VIRTIO_CON_PORT_OPEN    6u
#define VIRTIO_CON_PORT_NAME    7u

struct virtio_con_ctrl {
    u32 id;
    u16 event;
    u16 value;
} __attribute__((packed));

struct virtio_con_port {
    bool ready;
    bool guest_open;
    u8 tx_buf[VIRTIO_CON_BUF_SZ];
    u32 tx_len;
    u64 tx_bytes;
    u8 rx_buf[VIRTIO_CON_BUF_SZ];
    u32 rx_head;
    u32 rx_tail;
    u32 rx_count;
    u64 rx_bytes;
};

struct virtio_con {
    u32 status;
    u32 dev_feat_sel, drv_feat_sel;
    u32 drv_features;
    u32 queue_align;
    u32 queue_sel;
    u32 int_pend;
    struct virtq_state vq[VIRTIO_CON_QUEUES];
    struct virtio_con_ctrl ctrl_fifo[VIRTIO_CON_CTRL_FIFO_SZ];
    u32 ctrl_head;
    u32 ctrl_tail;
    u32 ctrl_count;
    struct virtio_con_port ports[VIRTIO_CON_MAX_PORTS];
    u64 bad_desc;
};

void virtio_con_reset(struct eshine_vm *vm);
void virtio_con_mmio_write(struct eshine_vm *vm, u32 vmid, u64 off, u64 val);
u64  virtio_con_mmio_read(struct eshine_vm *vm, u32 vmid, u64 off);
bool virtio_con_irq_ready(const struct eshine_vm *vm);
bool virtio_con_push_rx(struct eshine_vm *vm, u32 port,
                        const u8 *data, u32 len);
void virtio_con_dump(u32 vmid);

#endif /* ESHINE_VIRTIO_CON_H */
