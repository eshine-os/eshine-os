/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#ifndef GUEST_MINIUART_H
#define GUEST_MINIUART_H

#include "ipa.h"

#define UART0_BASE PLAT_GUEST_UART_IPA

#define UART_DR   0x00u
#define UART_FR   0x18u
#define FR_RXFE   (1u << 4)
#define FR_TXFF   (1u << 5)

/*
 * Use plain loads and stores. Writeback addressing can leave ISV clear, so
 * EL2 cannot identify the register to emulate.
 */
static inline unsigned int uart_read(unsigned long off)
{
    unsigned long addr = UART0_BASE + off;
    unsigned int v;

    __asm__ volatile("ldr %w0, [%1]" : "=r"(v) : "r"(addr));
    return v;
}

static inline void uart_write(unsigned long off, unsigned int v)
{
    unsigned long addr = UART0_BASE + off;

    __asm__ volatile("str %w0, [%1]" :: "r"(v), "r"(addr) : "memory");
}

#define UART_IMSC 0x38u
#define IRQ_RX    (1u << 4)
#define UART_IBRD 0x24u
#define UART_FBRD 0x28u
#define UART_LCRH 0x2Cu
#define UART_CR   0x30u
#define UART_IFLS 0x34u
#define UART_DMACR 0x48u
#define UART_PIDR0 0xFE0u
#define UART_CIDR0  0xFF0u
#define CR_UARTEN 0x001u
#define CR_TXE    0x100u
#define CR_RXE    0x200u

static inline void uart_putc(char c)
{
    while (uart_read(UART_FR) & FR_TXFF)
        ;
    uart_write(UART_DR, (unsigned char)c);
}

static inline void puts_uart(const char *s)
{
    while (*s)
        uart_putc(*s++);
}

#define GRX_SIZE 32u
static char grx[GRX_SIZE];
static volatile unsigned int grx_h, grx_t;

static inline void uart_pl011_init(void)
{
    unsigned int id, amba_ok, cell_ok;

    id = (uart_read(UART_PIDR0 + 0x0Cu) << 24) | (uart_read(UART_PIDR0 + 0x08u) << 16) |
         (uart_read(UART_PIDR0 + 0x04u) << 8) | uart_read(UART_PIDR0);
    amba_ok = (id == 0x00141011u);
    id = (uart_read(UART_CIDR0 + 0x0Cu) << 24) | (uart_read(UART_CIDR0 + 0x08u) << 16) |
         (uart_read(UART_CIDR0 + 0x04u) << 8) | uart_read(UART_CIDR0);
    cell_ok = (id == 0xB105F00Du);

    uart_write(UART_CR, 0u);
    uart_write(UART_IBRD, 13u);
    uart_write(UART_FBRD, 1u);
    uart_write(UART_LCRH, 0x70u);
    uart_write(UART_IFLS, 0x12u);
    uart_write(UART_DMACR, 0u);
    uart_write(UART_IMSC, IRQ_RX);
    uart_write(UART_CR, CR_UARTEN | CR_TXE | CR_RXE);

    if (amba_ok && cell_ok)
        puts_uart("pl011 on: amba 00141011\n");
    else
        puts_uart("pl011 FAIL: id\n");
}

static inline void uart_rx_isr(void)
{
    while (!(uart_read(UART_FR) & FR_RXFE)) {
        unsigned int n = (grx_h + 1) % GRX_SIZE;
        char c = (char)uart_read(UART_DR);

        if (n != grx_t) {
            grx[grx_h] = c;
            grx_h = n;
        }
    }
}

static inline char uart_getc(void)
{
    for (;;) {
        unsigned int t = grx_t;

        if (t != grx_h) {
            grx_t = (t + 1) % GRX_SIZE;
            return grx[t];
        }
        __asm__ volatile("wfi");
    }
}

#endif /* GUEST_MINIUART_H */
