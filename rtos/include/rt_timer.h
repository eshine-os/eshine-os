/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef RT_TIMER_H
#define RT_TIMER_H

/* Fragment of rtos.h, included in place; not self-contained. */

#define RT_TMAX 8u

typedef struct rt_timer {
    u64 deadline;
    u64 period;
    void (*fn)(void *);
    void *arg;
} rt_timer_t;

void rt_timer_init(rt_timer_t *t, void (*fn)(void *), void *arg);
int  rt_timer_start(rt_timer_t *t, u64 ticks, int periodic);
void rt_timer_stop(rt_timer_t *t);
void rt_timer_tick(void);

struct rt_ptimer {
    rt_timer_t tm;
    struct rt_proc *owner;
    int slot;
    int armed;
    u64 interval_ns;
    int signo;
    u64 value;
    u64 target_tid;
    u32 is_itimer;
    u32 overrun;
    u32 firing;
};

#endif /* RT_TIMER_H */
