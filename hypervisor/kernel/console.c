/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "kernel/include/console.h"
#include "drivers/include/uart.h"
#include "kernel/include/vcpu.h"

static volatile unsigned long con_lock;
static volatile long con_owner = -1;
static volatile unsigned long con_nest;
static volatile u32 con_ready;

void early_uart_putc(char c)
{
    if (c == '\n')
        uart_early_putc('\r');
    uart_early_putc(c);
}

void early_uart_puts(const char *s)
{
    while (*s)
        early_uart_putc(*s++);
}

void early_uart_puthex(u64 v)
{
    static const char hex[] = "0123456789abcdef";
    char buf[17];
    int i;

    buf[16] = '\0';
    for (i = 15; i >= 0; i--) {
        buf[i] = hex[v & 0xf];
        v >>= 4;
    }
    early_uart_puts(buf);
}

int console_is_ready(void)
{
    return con_ready != 0U;
}

void console_lock(void)
{
    u64 d;

    if (con_owner == (long)cpu_id()) {
        con_nest++;
        return;
    }
    /*
     * Mask local interrupts before taking the lock to prevent IRQ recursion.
     */
    for (;;) {
        unsigned long v;

        __asm__ volatile("mrs %0, daif" : "=r"(d));
        __asm__ volatile("msr daifset, #0xf" ::: "memory");
        __asm__ volatile("ldaxr %0, [%1]" : "=r"(v) : "r"(&con_lock) : "memory");
        if (!v) {
            unsigned long ok;

            __asm__ volatile("stxr %w0, %2, [%1]"
                             : "=&r"(ok)
                             : "r"(&con_lock), "r"(1UL) : "memory");
            if (!ok) {
                con_owner = (long)cpu_id();
                con_nest = 1;
                __asm__ volatile("msr daif, %0" :: "r"(d) : "memory");
                return;
            }
        }
        __asm__ volatile("msr daif, %0" :: "r"(d) : "memory");
        __asm__ volatile("wfe");
    }
}

void console_unlock(void)
{
    u64 d;

    __asm__ volatile("mrs %0, daif" : "=r"(d));
    __asm__ volatile("msr daifset, #0xf" ::: "memory");
    if (--con_nest == 0UL) {
        con_owner = -1;
        __asm__ volatile("stlr %0, [%1]" :: "r"(0UL), "r"(&con_lock) : "memory");
        __asm__ volatile("sev");
    }
    __asm__ volatile("msr daif, %0" :: "r"(d) : "memory");
}

void console_init(void)
{
    uart_init();
    __asm__ volatile("dmb ishst" ::: "memory");
    con_ready = 1U;
}

void console_putc(char c)
{
    if (!con_ready) {
        early_uart_putc(c);
        return;
    }
    console_lock();
    if (c == '\n')
        uart_putc('\r');
    uart_putc(c);
    console_unlock();
}

void console_puts(const char *s)
{
    if (!con_ready) {
        early_uart_puts(s);
        return;
    }
    console_lock();
    while (*s)
        console_putc(*s++);
    console_unlock();
}

void console_puthex(u64 v)
{
    static const char hex[] = "0123456789abcdef";
    char buf[17];
    int i;

    buf[16] = '\0';
    for (i = 15; i >= 0; i--) {
        buf[i] = hex[v & 0xf];
        v >>= 4;
    }
    console_puts(buf);
}
