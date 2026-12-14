/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "timer.h"

static rt_timer_t *tp[RT_TMAX];

void rt_timer_init(rt_timer_t *t, void (*fn)(void *), void *arg)
{
    t->deadline = 0;
    t->period = 0;
    t->fn = fn;
    t->arg = arg;
}

int rt_timer_start(rt_timer_t *t, u64 ticks, int periodic)
{
    unsigned int i;

    if (!t->fn || ticks == 0)
        return -1;
    t->deadline = rt_ticks + ticks;
    t->period = periodic ? ticks : 0;
    for (i = 0; i < RT_TMAX; i++) {
        if (tp[i] == t)
            return 0;
    }
    for (i = 0; i < RT_TMAX; i++) {
        if (!tp[i]) {
            tp[i] = t;
            return 0;
        }
    }
    return -1;
}

void rt_timer_stop(rt_timer_t *t)
{
    unsigned int i;

    t->deadline = 0;
    t->period = 0;
    for (i = 0; i < RT_TMAX; i++) {
        if (tp[i] == t)
            tp[i] = NULL;
    }
}

void rt_timer_tick(void)
{
    unsigned int i;

    /* Validate pool membership before dereferencing a timer. */
    static u8 guard_hit;

    if (!guard_hit) {
        for (i = 0; i < RT_TMAX; i++) {
            u64 v = (u64)tp[i];

            u64 base = (u64)rt_pool_base();

            if (v != 0 && !rt_ptimer_in_pool((void *)v) &&
                (v < base ||
                 v >= base + (u64)RT_POOL_MAX * sizeof(rt_task_t) ||
                 (v - base) % sizeof(rt_task_t) != 0)) {
                rt_puts_u64("tp-corrupt tick=", rt_ticks, " idx=");
                rt_puts_u64("", i, " val=");
                rt_puts_hex("", v, " cur=");
                rt_puts(rt_cur->name);
                rt_puts("\n");
                guard_hit = 1;
                break;
            }
        }
    }
    for (i = 0; i < RT_TMAX; i++) {
        rt_timer_t *t = tp[i];

        if (!t || !t->deadline)
            continue;
        if ((long long)rt_ticks - (long long)t->deadline >= 0) {
            if (t->period)
                t->deadline += t->period;
            else {
                /* The callback still needs the timer. */
                t->deadline = 0;
                tp[i] = NULL;
            }
            t->fn(t->arg);
        }
    }
}

u64 rt_time_mono_ns(void)
{
    u64 hz = vtimer_freq();
    u64 now = vtimer_now();

    /* CNTFRQ is 32 bits, so the fractional product fits in u64. */
    if (!hz)
        return 0;
    return (now / hz) * 1000000000ULL +
           (now % hz) * 1000000000ULL / hz;
}

u64 rt_time_real_ns(void)
{
    return RT_BOOT_EPOCH_NS + rt_time_mono_ns();
}
