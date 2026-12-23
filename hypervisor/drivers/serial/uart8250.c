/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
/*
 * The board selects the register stride and access width independently.
 * A zero divisor preserves the baud rate set by the bootloader.
 */
#include "drivers/include/uart.h"
#include "drivers/include/uart8250.h"
#include "platform/platform.h"

#ifndef PLAT_UART_REG_SHIFT
#define PLAT_UART_REG_SHIFT 2u
#endif

#ifndef PLAT_UART_REG_WIDTH
#define PLAT_UART_REG_WIDTH 32u
#endif

#ifndef PLAT_UART_DIVISOR
#define PLAT_UART_DIVISOR   0u
#endif

_Static_assert(PLAT_UART_REG_WIDTH == 8u || PLAT_UART_REG_WIDTH == 32u,
               "Unsupported UART register width");
_Static_assert(PLAT_UART_REG_WIDTH == 8u || (PLAT_UART_REG_SHIFT >= 2u &&
               (PLAT_UART_BASE & 3u) == 0), "Unaligned UART registers");
_Static_assert(PLAT_UART_DIVISOR <= 0xffffu, "Invalid UART divisor");

#define UART8250_RBR        0u  /* Receive Buffer Register (RO, DLAB=0) */
#define UART8250_THR        0u  /* Transmit Holding Register (WO, DLAB=0) */
#define UART8250_DLL        0u  /* Divisor Latch Low (RW, DLAB=1) */
#define UART8250_IER        1u  /* Interrupt Enable Register (RW, DLAB=0) */
#define UART8250_DLM        1u  /* Divisor Latch High (RW, DLAB=1) */
#define UART8250_FCR        2u  /* FIFO Control Register (WO) */
#define UART8250_LCR        3u  /* Line Control Register (RW) */
#define UART8250_MCR        4u  /* Modem Control Register (RW) */
#define UART8250_LSR        5u  /* Line Status Register (RO) */

#define FCR_FIFO_EN         (1u << 0)
#define FCR_RX_RESET        (1u << 1)
#define FCR_TX_RESET        (1u << 2)

#define LCR_WLEN_8N1        0x03u
#define LCR_DLAB            (1u << 7)

#define MCR_DTR             (1u << 0)
#define MCR_RTS             (1u << 1)

#define LSR_DR              (1u << 0)
#define LSR_THRE            (1u << 5)

static inline u64 reg_addr(u32 idx)
{
    return PLAT_UART_BASE + ((u64)idx << PLAT_UART_REG_SHIFT);
}

static inline void wr(u32 idx, u32 v)
{
#if PLAT_UART_REG_WIDTH == 8u
    *(volatile u8 *)reg_addr(idx) = (u8)v;
#else
    *(volatile u32 *)reg_addr(idx) = v;
#endif
}

static inline u32 rd(u32 idx)
{
#if PLAT_UART_REG_WIDTH == 8u
    return (u32)(*(volatile u8 *)reg_addr(idx));
#else
    return *(volatile u32 *)reg_addr(idx);
#endif
}

static void select_data_registers(void)
{
    /* DLAB selects the divisor latches instead of THR/RBR and IER. */
    u32 lcr = rd(UART8250_LCR);
    if (lcr & LCR_DLAB)
        wr(UART8250_LCR, lcr & ~LCR_DLAB);
}

void uart8250_init(void)
{
    select_data_registers();
    wr(UART8250_IER, 0);
    if (PLAT_UART_DIVISOR > 0u) {
        wr(UART8250_LCR, LCR_WLEN_8N1 | LCR_DLAB);
        wr(UART8250_DLL, PLAT_UART_DIVISOR & 0xFFu);
        wr(UART8250_DLM, (PLAT_UART_DIVISOR >> 8) & 0xFFu);
        wr(UART8250_LCR, LCR_WLEN_8N1);
    }
    wr(UART8250_FCR, FCR_FIFO_EN | FCR_RX_RESET | FCR_TX_RESET);
    wr(UART8250_MCR, MCR_DTR | MCR_RTS);
}

void uart8250_putc(char c)
{
    while ((rd(UART8250_LSR) & LSR_THRE) == 0u)
        ;
    wr(UART8250_THR, (u8)c);
}

/* Lockless physical-base polling write preserving bootloader baud configuration. */
void uart8250_early_putc(char c)
{
    select_data_registers();
    uart8250_putc(c);
}

char uart8250_getc(void)
{
    while ((rd(UART8250_LSR) & LSR_DR) == 0u)
        ;
    return (char)(rd(UART8250_RBR) & 0xFFu);
}

int uart8250_getc_poll(void)
{
    if ((rd(UART8250_LSR) & LSR_DR) == 0u)
        return -1;
    return (int)(rd(UART8250_RBR) & 0xFFu);
}

const struct uart_ops uart8250_ops = {
    .name       = "uart8250",
    .init       = uart8250_init,
    .putc       = uart8250_putc,
    .early_putc = uart8250_early_putc,
    .getc_poll  = uart8250_getc_poll,
};
