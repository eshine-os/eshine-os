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

/* Early and fatal output cannot use locks or exclusive stores. Drops are
 * best-effort per CPU because an exception can interrupt normal output.
 */
extern u32 uart_tx_drops[PLAT_HOST_CPUS];

static inline int uart_wait_tx(u32 (*read_reg)(u32), u32 reg, u32 mask,
                               u32 ready, u32 cpu)
{
    static u32 stalled[PLAT_HOST_CPUS];

    if (cpu >= PLAT_HOST_CPUS)
        return (read_reg(reg) & mask) == ready;

    /* Use a fixed poll budget independent of timer setup.
     * After a timeout, probe once per byte until the transmitter recovers. Never log through a stuck UART.
     */
    u32 limit = __atomic_load_n(&stalled[cpu], __ATOMIC_RELAXED) ? 1u : 65536u;

    for (u32 i = 0; i < limit; i++) {
        if ((read_reg(reg) & mask) == ready) {
            __atomic_store_n(&stalled[cpu], 0u, __ATOMIC_RELAXED);
            return 1;
        }
    }
    __atomic_store_n(&stalled[cpu], 1u, __ATOMIC_RELAXED);
    u32 n = __atomic_load_n(&uart_tx_drops[cpu], __ATOMIC_RELAXED);
    if (n != ~0u)
        __atomic_store_n(&uart_tx_drops[cpu], n + 1u, __ATOMIC_RELAXED);
    return 0;
}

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
