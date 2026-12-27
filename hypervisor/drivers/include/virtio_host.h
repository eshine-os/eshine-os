/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_VIRTIO_HOST_H
#define ESHINE_VIRTIO_HOST_H
#include "drivers/include/virtio.h"
#include "drivers/include/virtio_latency.h"

#define BLK_FIRST 2048UL
#define BLK_END   10240UL
#define BLK_MAX_BYTES 65536u
#define VIRTIO_NET_F_MRG_RXBUF (1u << 15)

static inline u32 net_hdr_len(u32 features)
{
    return VIRTIO_NET_HDR + ((features & VIRTIO_NET_F_MRG_RXBUF) ? sizeof(u16) : 0);
}

bool host_io_start(void);
void host_io_stop(void);
bool host_has_disk(void);
enum virtio_io_rc host_block_rc(u32 type, u64 sector, u8 *data, u32 len);
bool host_block(u32 type, u64 sector, u8 *data, u32 len);
bool host_has_net(void);
enum virtio_io_rc host_send_rc(const u8 *frame, u32 len);
bool host_send(const u8 *frame, u32 len);
enum virtio_io_rc host_receive_rc(u8 *frame, u32 max, u32 *out_bytes,
                                  bool *invalid_comp, u64 *quarantined_base);
void host_io_log_rx_err(bool invalid_comp, u64 quarantined_base);
u32 host_receive(u8 *frame, u32 max);
const struct virtio_lat_stats *host_blk_lat_stats(void);
const struct virtio_lat_stats *host_net_lat_stats(void);
#endif
