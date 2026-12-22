/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef RT_TIMER_H
#define RT_TIMER_H

/* Fragment of rtos.h, included in place; not self-contained. */

#define RT_TMAX 8u

typedef void (*rt_timer_fn)(void *, u64 generation);

typedef struct rt_timer {
    rt_timer_fn fn;
    void *arg;
} rt_timer_t;

void rt_timer_init(rt_timer_t *t, rt_timer_fn fn, void *arg);
int  rt_timer_start(rt_timer_t *t, u64 ticks, int periodic, u64 generation);
u64 rt_timer_deadline(const rt_timer_t *t);
void rt_timer_stop(rt_timer_t *t);
void rt_timer_tick(void);

#define RT_HRTIMER_MAX   32u
#define RT_HRTIMER_NONE  0xFFFFFFFFu

enum rt_hrtimer_state {
    RT_HRTIMER_IDLE = 0,
    RT_HRTIMER_ARMED = 1,
    RT_HRTIMER_RUNNING = 2,
};

struct rt_hrtimer {
    u64 deadline_cycles;
    void (*fn)(struct rt_hrtimer *);
    void *arg;
    u64 abs_real_ns;
    u32 cpu;
    u32 heap_idx;
    u8 state;
    u8 clock_id;
    u8 is_abstime;
    u8 fired;
};

void rt_timekeeper_init(void);
void rt_timekeeper_set_realtime(u64 real_ns);
void rt_time_read_snapshot(u64 *mono_ns, u64 *real_ns, u64 *now_cycles);
u64  rt_cycles_to_ns(u64 cycles);
u64  rt_ns_to_cycles_ceil(u64 ns);

void rt_hrtimer_init(void);
void rt_vtimer_cpu_init(void);
void rt_vtimer_isr(void);
void rt_vtimer_reprogram_local(void);

void rt_hrtimer_setup(struct rt_hrtimer *ht, void (*fn)(struct rt_hrtimer *),
                      void *arg);
int  rt_hrtimer_start_ns(struct rt_hrtimer *ht, u64 rel_ns);
void rt_hrtimer_cancel(struct rt_hrtimer *ht);
int  rt_hrtimer_sleep_until(u64 deadline_cycles, u32 clock_id, u8 is_abstime,
                            u64 abs_real_ns);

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
