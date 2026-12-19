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

static void timer_arm_next(void)
{
    u64 now;

    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(now));
    __asm__ volatile("msr cnthp_cval_el2, %0" :: "r"(now + tick_cycles));
    __asm__ volatile("msr cnthp_ctl_el2, %0" :: "r"(1UL));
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
    timer_arm_next();
}

void timer_handler(void)
{
    /* Only CPU 0 advances the shared host tick counter. */
    if (cpu_id() == 0U)
        ticks++;
    timer_arm_next();
}

u64 timer_ticks(void)
{
    return ticks;
}

u64 timer_hz(void)
{
    return PLAT_HOST_TICK_HZ;
}

u64 timer_freq(void)
{
    return freq;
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
