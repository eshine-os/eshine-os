/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_UART_H
#define ESHINE_UART_H

#include "platform/platform.h"

struct uart_ops {
    const char *name;
    void (*init)(void);
    void (*putc)(char c);
    void (*early_putc)(char c);
    int  (*getc_poll)(void);
};

#include PLAT_UART_HEADER

static inline const struct uart_ops *uart_active_ops(void)
{
    return &PLAT_UART_OPS;
}

static inline const char *uart_name(void)
{
    return uart_active_ops()->name;
}

static inline void uart_init(void)
{
    uart_active_ops()->init();
}

static inline void uart_putc(char c)
{
    uart_active_ops()->putc(c);
}

static inline void uart_early_putc(char c)
{
    uart_active_ops()->early_putc(c);
}

/* Returns -1 when the RX FIFO is empty. */
static inline int uart_getc_poll(void)
{
    return uart_active_ops()->getc_poll();
}

#endif /* ESHINE_UART_H */
