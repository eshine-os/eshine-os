/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_PL011_H
#define ESHINE_PL011_H

#include "kernel/include/types.h"

struct uart_ops;

void pl011_init(void);
void pl011_putc(char c);
char pl011_getc(void);
int  pl011_getc_poll(void);   /* 非阻塞:-1=无输入 */

extern const struct uart_ops pl011_ops;

#endif /* ESHINE_PL011_H */
