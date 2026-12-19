/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include <stdbool.h>

#include "kernel/include/backtrace.h"
#include "kernel/include/console.h"
#include "kernel/include/vcpu.h"

#define EL2_BT_MAX_DEPTH   16U
#define EL2_SEC_STACK_SIZE 0x1000UL
#define EL2_MAX_CPUS       4U

extern char __text_start[];
extern char __text_end[];
extern char __stack_bottom[];
extern char __stack_top[];
extern char secondary_stack_bottom[];
extern char secondary_stack_top[];

/* Per-CPU guard prevents recursive backtrace faults during fatal exceptions. */
static volatile u32 bt_active[EL2_MAX_CPUS];

static bool bt_fp_valid(u64 fp, u64 lo, u64 hi)
{
    if (fp == 0UL || (fp & 0xFUL) != 0UL)
        return false;
    if (hi <= lo || (hi - lo) < 16UL)
        return false;
    return fp >= lo && fp <= hi - 16UL;
}

static bool bt_resolve_stack(u32 cpu, u64 fp, u64 *lo_out, u64 *hi_out)
{
    u64 main_lo, main_hi;
    u64 excp_lo, excp_hi;

    if (cpu >= EL2_MAX_CPUS)
        return false;

    if (cpu == 0U) {
        main_lo = (u64)__stack_bottom;
        main_hi = (u64)__stack_top;
    } else {
        main_hi = (u64)secondary_stack_top - (u64)(cpu - 1U) * EL2_SEC_STACK_SIZE;
        main_lo = main_hi - EL2_SEC_STACK_SIZE;
        if (main_lo < (u64)secondary_stack_bottom)
            return false;
    }

    if (bt_fp_valid(fp, main_lo, main_hi)) {
        *lo_out = main_lo;
        *hi_out = main_hi;
        return true;
    }

    excp_lo = (u64)&excp_stacks[cpu][0];
    excp_hi = (u64)&excp_stacks[cpu][512];
    if (bt_fp_valid(fp, excp_lo, excp_hi)) {
        *lo_out = excp_lo;
        *hi_out = excp_hi;
        return true;
    }

    return false;
}

static void bt_put_idx(u32 idx)
{
    early_uart_putc((char)('0' + (idx / 10U)));
    early_uart_putc((char)('0' + (idx % 10U)));
}

void el2_backtrace_dump(u64 fp, u64 elr)
{
    u32 cpu = cpu_id();
    u64 lo = 0UL, hi = 0UL;
    u64 text_lo = (u64)__text_start;
    u64 text_hi = (u64)__text_end;
    u32 depth;

    if (cpu >= EL2_MAX_CPUS) {
        early_uart_puts("  [bt] invalid cpu id\n");
        return;
    }
    if (bt_active[cpu] != 0U) {
        early_uart_puts("  [bt] recursive fault suppressed\n");
        return;
    }
    bt_active[cpu] = 1U;
    __asm__ volatile("dmb ishst" ::: "memory");

    early_uart_puts("  backtrace (cpu=");
    early_uart_putc((char)('0' + cpu));
    early_uart_puts(" elr=0x");
    early_uart_puthex(elr);
    early_uart_puts(" fp=0x");
    early_uart_puthex(fp);
    early_uart_puts("):\n");

    if (!bt_resolve_stack(cpu, fp, &lo, &hi)) {
        early_uart_puts("    [bt] fp outside valid EL2 stack\n");
        bt_active[cpu] = 0U;
        return;
    }

    for (depth = 0U; depth < EL2_BT_MAX_DEPTH; depth++) {
        const volatile u64 *frame = (const volatile u64 *)fp;
        u64 next_fp = frame[0];
        u64 lr = frame[1];

        early_uart_puts("    #");
        bt_put_idx(depth);
        early_uart_puts(" fp=0x");
        early_uart_puthex(fp);
        early_uart_puts(" lr=0x");
        early_uart_puthex(lr);
        if (lr >= text_lo && lr < text_hi)
            early_uart_puts(" [el2]");
        early_uart_puts("\n");

        if (next_fp == 0UL)
            break;
        if (next_fp <= fp || !bt_fp_valid(next_fp, lo, hi)) {
            early_uart_puts("    [bt] stop (non-increasing or out-of-bounds fp=0x");
            early_uart_puthex(next_fp);
            early_uart_puts(")\n");
            break;
        }
        fp = next_fp;
    }

    if (depth == EL2_BT_MAX_DEPTH)
        early_uart_puts("    [bt] truncated at max depth\n");

    bt_active[cpu] = 0U;
}
