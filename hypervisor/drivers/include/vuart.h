/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_VUART_H
#define ESHINE_VUART_H

#include <stdbool.h>

#include "drivers/include/virtio_latency.h"
#include "kernel/include/types.h"

#define VUART_RX_SIZE 64UL
#define VUART_TX_SIZE 128UL

struct vuart {
    unsigned long lock;
    char rx[VUART_RX_SIZE];
    u32  rx_h, rx_t;
    char tx[VUART_TX_SIZE];
    u32  tx_len;
    bool tx_tagged;
    u32  imsc;
    u32  ris;
    u32  cr, ibrd, fbrd, lcr_h, ifls, dmacr;
    u64  flush_at;
};

void vuart_init(struct vuart *vu);
void vuart_rx_push(struct vuart *vu, char c);
bool vuart_rx_has_data(const struct vuart *vu);

u64  vuart_mmio_read(struct vuart *vu, u64 off);
void vuart_mmio_write(struct vuart *vu, u32 vmid, u64 off, u64 val, bool fg);

void vuart_tx_flush(struct vuart *vu, u32 vmid);

bool vuart_rx_irq_ready(const struct vuart *vu);
const struct virtio_lat_stats *vuart_lat_stats(void);

#endif /* ESHINE_VUART_H */
