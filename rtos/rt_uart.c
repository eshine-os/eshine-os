/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "miniuart.h"

#define RRX_SIZE 64u
static char rrx[RRX_SIZE];
static volatile unsigned int rrx_h, rrx_t;

void rt_uart_drain_isr(void)
{
    while (!(uart_read(UART_FR) & FR_RXFE)) {
        unsigned int n = (rrx_h + 1) % RRX_SIZE;
        char c = (char)uart_read(UART_DR);

        if (n != rrx_t) {
            rrx[rrx_h] = c;
            rrx_h = n;
        }
    }
}

int rt_getc_nb(void)
{
    unsigned int t = rrx_t;

    if (t == rrx_h)
        return -1;
    rrx_t = (t + 1) % RRX_SIZE;
    return (unsigned char)rrx[t];
}

int rt_rx_pending(void)
{
    return rrx_h != rrx_t;
}

static unsigned long puts_lk;

void rt_puts(const char *s)
{
    u64 d = rt_spin_lock(&puts_lk);

    puts_uart(s);
    rt_spin_unlock(&puts_lk, d);
}

void rt_puts_u64(const char *pfx, u64 v, const char *sfx)
{
    char digits[24];
    unsigned int i = sizeof(digits) - 1;

    digits[i] = '\0';
    do {
        digits[--i] = (char)('0' + (v % 10));
        v /= 10;
    } while (v);
    {
        char line[96];
        unsigned int n = 0, j;

        for (j = 0; pfx[j] && n < sizeof(line) - 1; j++)
            line[n++] = pfx[j];
        for (j = i; digits[j] && n < sizeof(line) - 1; j++)
            line[n++] = digits[j];
        for (j = 0; sfx[j] && n < sizeof(line) - 1; j++)
            line[n++] = sfx[j];
        line[n] = '\0';
        rt_puts(line);
    }
}

/* A panic may interrupt the lock holder. Write directly to the UART. */
void rt_puts_hex(const char *pfx, u64 v, const char *sfx)
{
    char line[64];
    unsigned int n = 0, j;
    static const char hex[] = "0123456789abcdef";
    int k;

    for (j = 0; pfx[j] && n < sizeof(line) - 1; j++)
        line[n++] = pfx[j];
    for (k = 60; k > 0; k -= 4)
        if ((v >> k) & 0xFu)
            break;
    for (; k >= 0 && n < sizeof(line) - 1; k -= 4)
        line[n++] = hex[(v >> k) & 0xFu];
    for (j = 0; sfx[j] && n < sizeof(line) - 1; j++)
        line[n++] = sfx[j];
    line[n] = '\0';
    puts_uart(line);
}

void rt_puts_n(const char *s, u32 len)
{
    u64 d = rt_spin_lock(&puts_lk);

    for (u32 i = 0; i < len; i++)
        uart_putc(s[i]);
    rt_spin_unlock(&puts_lk, d);
}
