/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_UART8250_H
#define ESHINE_UART8250_H

#include "kernel/include/types.h"

struct uart_ops;

void uart8250_init(void);
void uart8250_putc(char c);
void uart8250_early_putc(char c);
char uart8250_getc(void);
int  uart8250_getc_poll(void);   /* Non-blocking: -1 when RX FIFO is empty */

extern const struct uart_ops uart8250_ops;

#endif /* ESHINE_UART8250_H */
