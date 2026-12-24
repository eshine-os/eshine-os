/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "drivers/include/timer.h"
#include "kernel/include/vcpu.h"
#include "platform/platform.h"

_Static_assert(PLAT_HOST_TICK_HZ >= 10UL && PLAT_HOST_TICK_HZ <= 10000UL,
               "PLAT_HOST_TICK_HZ must be in [10, 10000]");

static u64 ticks;
static u64 freq;
static u64 tick_cycles;

static u64 next_tick[PLAT_HOST_CPUS];

static void timer_arm(u64 cycles)
{
    __asm__ volatile("msr cnthp_cval_el2, %0\n\tisb" :: "r"(cycles) : "memory");
}

/* Local comparator only. A stale request just causes a fresh scheduler
 * check, never a direct injection into a possibly recycled VM slot. */
void timer_request_deadline(u64 cycles)
{
    u64 flags, armed;

    __asm__ volatile("mrs %0, daif\n\tmsr daifset, #2" : "=r"(flags) :: "memory");
    __asm__ volatile("mrs %0, cnthp_cval_el2" : "=r"(armed));
    if (cycles < armed)
        timer_arm(cycles);
    __asm__ volatile("msr daif, %0" :: "r"(flags) : "memory");
}

void timer_init(void)
{
    if (cpu_id() == 0U) {
        __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
        tick_cycles = freq / PLAT_HOST_TICK_HZ;
        if (tick_cycles == 0UL)
            tick_cycles = 1UL;
        __asm__ volatile("dsb ishst" ::: "memory");
    }
    u64 now = timer_now_cycles();

    /* Align ticks to the same counter origin as FRT frame replenishment. */
    next_tick[cpu_id()] = now - now % tick_cycles + tick_cycles;
    timer_arm(next_tick[cpu_id()]);
    __asm__ volatile("msr cnthp_ctl_el2, %0\n\tisb" :: "r"(1UL));
}

u32 timer_handler(void)
{
    u32 cpu = cpu_id();
    u64 now = timer_now_cycles();
    u32 tick = now >= next_tick[cpu];

    if (tick) {
        next_tick[cpu] = now - now % tick_cycles + tick_cycles;
        if (cpu == 0U)
            ticks++;
    }
    timer_arm(next_tick[cpu]);
    return tick;
}

u64 timer_ticks(void)
{
    return ticks;
}

u64 timer_hz(void)
{
    return PLAT_HOST_TICK_HZ;
}

u64 timer_tick_cycles(void)
{
    return tick_cycles;
}

u64 timer_now_cycles(void)
{
    u64 now;

    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(now));
    return now;
}

u64 timer_now_ms(void)
{
    u64 now, f = freq;

    if (!f)
        return 0UL;
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(now));
    return (now / f) * 1000UL + ((now % f) * 1000UL) / f;
}
