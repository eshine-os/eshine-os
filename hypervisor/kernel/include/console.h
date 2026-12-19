/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_CONSOLE_H
#define ESHINE_CONSOLE_H

#include "kernel/include/types.h"

void early_uart_putc(char c);
void early_uart_puts(const char *s);
void early_uart_puthex(u64 v);

void console_init(void);
int  console_is_ready(void);
void console_putc(char c);
void console_puts(const char *s);
void console_puthex(u64 v);

void console_lock(void);
void console_unlock(void);

#endif /* ESHINE_CONSOLE_H */
