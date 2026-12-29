/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "kernel/include/console.h"
#include "kernel/include/panic.h"

void panic(const char *msg)
{
    __asm__ volatile("msr daifset, #0xf" ::: "memory");
    early_uart_puts("\n[panic] ");
    early_uart_puts(msg);
    early_uart_puts("\n");
    for (;;)
        __asm__ volatile("wfi");
}
