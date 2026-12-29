/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#ifndef VM1_PRINT_H
#define VM1_PRINT_H

#include "miniuart.h"
#include "hvc.h"

static void put_hex64(u64 v)
{
    char hex[17];
    int i;

    for (i = 15; i >= 0; i--) {
        hex[i] = "0123456789abcdef"[v & 0xFUL];
        v >>= 4;
    }
    hex[16] = '\0';
    puts_uart(hex);
}

static void put_dec(unsigned int v)
{
    char buf[12];
    int i = 0;

    if (v == 0u) {
        uart_putc('0');
        return;
    }
    while (v > 0u && i < 11) {
        buf[i++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (i > 0)
        uart_putc(buf[--i]);
}

#endif
