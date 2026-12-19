/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_VIRTIO_HOST_H
#define ESHINE_VIRTIO_HOST_H
#include "drivers/include/virtio.h"

#define BLK_FIRST 2048UL
#define BLK_END   10240UL
#define BLK_MAX_BYTES 65536u
#define VIRTIO_NET_F_MRG_RXBUF (1u << 15)

static inline u32 net_hdr_len(u32 features)
{
    return VIRTIO_NET_HDR + ((features & VIRTIO_NET_F_MRG_RXBUF) ? sizeof(u16) : 0);
}

struct vq_desc {
    u64 addr;
    u32 len;
    u16 flags;
    u16 next;
};

void host_io_start(void);
bool host_has_disk(void);
bool host_block(u32 type, u64 sector, u8 *data, u32 len);
bool host_has_net(void);
bool host_send(const u8 *frame, u32 len);
u32 host_receive(u8 *frame, u32 max);
#endif
