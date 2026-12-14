/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_UART_H
#define ESHINE_UART_H

#include "platform/platform.h"
#include PLAT_UART_HEADER

static inline void uart_init(void)
{
    PLAT_UART_INIT();
}

static inline void uart_putc(char c)
{
    PLAT_UART_PUTC(c);
}

/* Returns -1 when the RX FIFO is empty. */
static inline int uart_getc_poll(void)
{
    return PLAT_UART_GETC_POLL();
}

#endif /* ESHINE_UART_H */
