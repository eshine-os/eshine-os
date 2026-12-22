/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "timer.h"

/* The tick path compares keys but never dereferences caller-owned timers. */
static unsigned long timer_lock;
static struct timer_slot {
    const rt_timer_t *key;
    rt_timer_t callback;
    u64 deadline;
    u64 period;
    u64 generation;
} timers[RT_TMAX];

/* Seqlock-protected timekeeper backed by CNTVCT_EL0 / CNTFRQ_EL0. */
struct rt_timekeeper {
    unsigned long lock;
    u64 seq;
    u64 freq;
    u64 tick_period;
    u32 mult;
    u32 shift;
    u64 base_cycles;
    u64 base_mono_ns;
    s64 real_offset_ns;
};

static struct rt_timekeeper tk;

/* Per-CPU static-capacity min-heap and unified CNTV_CVAL_EL0 state. */
struct rt_hrtimer_cpu {
    unsigned long lock;
    u64 next_sched_tick;
    u64 tick_period;
    struct rt_hrtimer *heap[RT_HRTIMER_MAX];
    u32 count;
    u32 online;
    u32 need_reprogram;
};

static struct rt_hrtimer_cpu hr_cpu[RT_NCPU];

static void rt_hrtimer_clock_was_set(void);

static inline u64 vtimer_now_ordered(void)
{
    __asm__ volatile("isb" ::: "memory");
    return vtimer_now();
}

/*
 * Overflow-free shift/split scaling:
 *   floor((cycles * mult) / 2^shift)
 * Splitting cycles = hi * 2^32 + lo with mult <= 2^32 - 1 and shift <= 32
 * guarantees hi * mult < 2^64, lo * mult < 2^64, and exact division by 2^shift
 * without losing carries because 2^32 is an integer multiple of 2^shift.
 */
static u64 cycles_to_ns_scaled(u64 cycles, u32 mult, u32 shift)
{
    u64 hi = cycles >> 32;
    u64 lo = cycles & 0xFFFFFFFFULL;
    u64 p_hi = hi * (u64)mult;
    u64 p_lo = lo * (u64)mult;

    return (p_hi << (32u - shift)) + (p_lo >> shift);
}

static void tk_calc_mult_shift(u64 freq, u32 *mult_out, u32 *shift_out)
{
    u32 shift;

    /* 10^9 < 2^30, so (10^9 << 32) + freq/2 < 2^63 for any 32-bit CNTFRQ. */
    for (shift = 32u; shift > 0u; shift--) {
        u64 num = (1000000000ULL << shift) + (freq >> 1);
        u64 m = num / freq;

        if (m <= 0xFFFFFFFFULL) {
            *mult_out = (u32)m;
            *shift_out = shift;
            return;
        }
    }
    *mult_out = (u32)((1000000000ULL + (freq >> 1)) / freq);
    *shift_out = 0u;
}

void rt_timekeeper_init(void)
{
    u64 freq = vtimer_freq();
    u64 now = vtimer_now_ordered();
    u32 mult = 0, shift = 0;

    if (freq)
        tk_calc_mult_shift(freq, &mult, &shift);
    tk.lock = 0;
    tk.freq = freq;
    tk.tick_period = freq ? (freq / RT_HZ) : 1ULL;
    if (!tk.tick_period)
        tk.tick_period = 1ULL;
    tk.mult = mult;
    tk.shift = shift;
    tk.base_cycles = now;
    tk.base_mono_ns = 0;
    tk.real_offset_ns = (s64)RT_BOOT_EPOCH_NS;
    __atomic_store_n(&tk.seq, 0ULL, __ATOMIC_RELEASE);
}

u64 rt_cycles_to_ns(u64 cycles)
{
    if (!tk.freq)
        return 0;
    return cycles_to_ns_scaled(cycles, tk.mult, tk.shift);
}

u64 rt_ns_to_cycles_ceil(u64 ns)
{
    u64 freq = tk.freq;
    u64 sec, rem, sec_cycles, rem_cycles;

    if (!freq || !ns)
        return 0;
    sec = ns / 1000000000ULL;
    rem = ns % 1000000000ULL;
    if (sec > (~0ULL) / freq)
        return ~0ULL;
    sec_cycles = sec * freq;
    /* rem < 10^9 and CNTFRQ is 32-bit, so rem * freq + 999999999 < 4.3e18. */
    rem_cycles = (rem * freq + 999999999ULL) / 1000000000ULL;
    if (sec_cycles > (~0ULL) - rem_cycles)
        return ~0ULL;
    return sec_cycles + rem_cycles;
}

void rt_time_read_snapshot(u64 *mono_ns, u64 *real_ns, u64 *now_cycles)
{
    u64 seq, base_cycles, base_mono_ns, now, delta, mono;
    s64 real_off, real_s;
    u32 mult, shift;

    if (!tk.freq) {
        if (mono_ns)
            *mono_ns = 0;
        if (real_ns)
            *real_ns = RT_BOOT_EPOCH_NS;
        if (now_cycles)
            *now_cycles = 0;
        return;
    }

    for (;;) {
        seq = __atomic_load_n(&tk.seq, __ATOMIC_ACQUIRE);
        if (seq & 1ULL) {
            __asm__ volatile("yield" ::: "memory");
            continue;
        }
        base_cycles = tk.base_cycles;
        base_mono_ns = tk.base_mono_ns;
        real_off = tk.real_offset_ns;
        mult = tk.mult;
        shift = tk.shift;
        now = vtimer_now_ordered();
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&tk.seq, __ATOMIC_RELAXED) == seq)
            break;
    }

    delta = (now >= base_cycles) ? (now - base_cycles) : 0ULL;
    mono = base_mono_ns + cycles_to_ns_scaled(delta, mult, shift);
    real_s = (s64)mono + real_off;

    if (mono_ns)
        *mono_ns = mono;
    if (real_ns)
        *real_ns = (real_s > 0) ? (u64)real_s : 0ULL;
    if (now_cycles)
        *now_cycles = now;
}

u64 rt_time_mono_ns(void)
{
    u64 mono;

    rt_time_read_snapshot(&mono, NULL, NULL);
    return mono;
}

u64 rt_time_real_ns(void)
{
    u64 real;

    rt_time_read_snapshot(NULL, &real, NULL);
    return real;
}

void rt_timekeeper_set_realtime(u64 real_ns)
{
    u64 d = rt_spin_lock(&tk.lock);
    u64 seq = __atomic_load_n(&tk.seq, __ATOMIC_RELAXED);
    u64 now = vtimer_now_ordered();
    u64 delta = (now >= tk.base_cycles) ? (now - tk.base_cycles) : 0ULL;
    u64 mono = tk.base_mono_ns + cycles_to_ns_scaled(delta, tk.mult, tk.shift);

    __atomic_store_n(&tk.seq, seq + 1ULL, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    tk.real_offset_ns = (s64)real_ns - (s64)mono;
    __atomic_store_n(&tk.seq, seq + 2ULL, __ATOMIC_RELEASE);
    rt_spin_unlock(&tk.lock, d);

    rt_hrtimer_clock_was_set();
}

/* Min-heap helpers (caller holds hc->lock). */
static void heap_swap(struct rt_hrtimer_cpu *hc, u32 a, u32 b)
{
    struct rt_hrtimer *tmp = hc->heap[a];

    hc->heap[a] = hc->heap[b];
    hc->heap[b] = tmp;
    hc->heap[a]->heap_idx = a;
    hc->heap[b]->heap_idx = b;
}

static void heap_sift_up(struct rt_hrtimer_cpu *hc, u32 idx)
{
    while (idx > 0u) {
        u32 parent = (idx - 1u) >> 1;

        if (hc->heap[parent]->deadline_cycles <= hc->heap[idx]->deadline_cycles)
            break;
        heap_swap(hc, parent, idx);
        idx = parent;
    }
}

static void heap_sift_down(struct rt_hrtimer_cpu *hc, u32 idx)
{
    for (;;) {
        u32 left = (idx << 1) + 1u;
        u32 right = left + 1u;
        u32 smallest = idx;

        if (left < hc->count &&
            hc->heap[left]->deadline_cycles < hc->heap[smallest]->deadline_cycles)
            smallest = left;
        if (right < hc->count &&
            hc->heap[right]->deadline_cycles < hc->heap[smallest]->deadline_cycles)
            smallest = right;
        if (smallest == idx)
            break;
        heap_swap(hc, idx, smallest);
        idx = smallest;
    }
}

static int heap_push_locked(struct rt_hrtimer_cpu *hc, struct rt_hrtimer *ht)
{
    u32 idx;

    if (hc->count >= RT_HRTIMER_MAX)
        return -1;
    idx = hc->count++;
    hc->heap[idx] = ht;
    ht->heap_idx = idx;
    heap_sift_up(hc, idx);
    return 0;
}

static void heap_remove_locked(struct rt_hrtimer_cpu *hc, struct rt_hrtimer *ht)
{
    u32 idx = ht->heap_idx;
    u32 last;

    if (idx >= hc->count || hc->heap[idx] != ht)
        return;
    last = --hc->count;
    ht->heap_idx = RT_HRTIMER_NONE;
    if (idx != last) {
        hc->heap[idx] = hc->heap[last];
        hc->heap[idx]->heap_idx = idx;
        hc->heap[last] = NULL;
        if (idx > 0u &&
            hc->heap[idx]->deadline_cycles < hc->heap[(idx - 1u) >> 1]->deadline_cycles)
            heap_sift_up(hc, idx);
        else
            heap_sift_down(hc, idx);
    } else {
        hc->heap[last] = NULL;
    }
}

static struct rt_hrtimer *heap_pop_locked(struct rt_hrtimer_cpu *hc)
{
    struct rt_hrtimer *top = hc->heap[0];

    heap_remove_locked(hc, top);
    return top;
}

static void heap_rebuild_locked(struct rt_hrtimer_cpu *hc)
{
    u32 i;

    if (hc->count <= 1u)
        return;
    for (i = hc->count / 2u; i > 0u; i--)
        heap_sift_down(hc, i - 1u);
}

/*
 * Program local CNTV_CVAL_EL0 = min(next_sched_tick, hrtimer_heap_top).
 * Must be called on the CPU that owns hc, with hc->lock held (IRQs masked).
 */
static void vtimer_program_locked(struct rt_hrtimer_cpu *hc)
{
    u64 target = hc->next_sched_tick;

    if (hc->count > 0u && hc->heap[0]->deadline_cycles < target)
        target = hc->heap[0]->deadline_cycles;
    __asm__ volatile("msr cntv_cval_el0, %0\n\t"
                     "msr cntv_ctl_el0, %1\n\t"
                     "isb"
                     :: "r"(target), "r"(1UL) : "memory");
}

void rt_hrtimer_init(void)
{
    u32 c, i;

    for (c = 0; c < RT_NCPU; c++) {
        hr_cpu[c].lock = 0;
        hr_cpu[c].next_sched_tick = 0;
        hr_cpu[c].tick_period = tk.tick_period ? tk.tick_period : 1ULL;
        hr_cpu[c].count = 0;
        hr_cpu[c].online = 0;
        hr_cpu[c].need_reprogram = 0;
        for (i = 0; i < RT_HRTIMER_MAX; i++)
            hr_cpu[c].heap[i] = NULL;
    }
}

void rt_vtimer_cpu_init(void)
{
    u32 c = rt_cpu_id();
    struct rt_hrtimer_cpu *hc = &hr_cpu[c];
    u64 d = rt_spin_lock(&hc->lock);
    u64 now = vtimer_now_ordered();
    u64 period = tk.tick_period ? tk.tick_period : 1ULL;

    hc->tick_period = period;
    hc->next_sched_tick = now + period;
    hc->online = 1u;
    hc->need_reprogram = 0u;
    vtimer_program_locked(hc);
    rt_spin_unlock(&hc->lock, d);
}

void rt_vtimer_reprogram_local(void)
{
    u32 c = rt_cpu_id();
    struct rt_hrtimer_cpu *hc = &hr_cpu[c];

    if (!__atomic_load_n(&hc->need_reprogram, __ATOMIC_ACQUIRE))
        return;
    {
        u64 d = rt_spin_lock(&hc->lock);

        __atomic_store_n(&hc->need_reprogram, 0u, __ATOMIC_RELAXED);
        if (hc->online)
            vtimer_program_locked(hc);
        rt_spin_unlock(&hc->lock, d);
    }
}

void rt_vtimer_isr(void)
{
    u32 c = rt_cpu_id();
    struct rt_hrtimer_cpu *hc = &hr_cpu[c];
    bool sched_due = false;
    bool hrtimer_woke = false;

    for (;;) {
        struct rt_hrtimer *due = NULL;
        void (*cb)(struct rt_hrtimer *) = NULL;
        u64 d, now;

        d = rt_spin_lock(&hc->lock);
        now = vtimer_now_ordered();

        if (hc->count > 0u && hc->heap[0]->deadline_cycles <= now) {
            due = heap_pop_locked(hc);
            cb = due->fn;
            due->state = RT_HRTIMER_RUNNING;
            rt_spin_unlock(&hc->lock, d);

            if (cb)
                cb(due);

            d = rt_spin_lock(&hc->lock);
            if (due->state == RT_HRTIMER_RUNNING) {
                due->state = RT_HRTIMER_IDLE;
                __atomic_store_n(&due->fired, 1u, __ATOMIC_RELEASE);
            }
            rt_spin_unlock(&hc->lock, d);
            hrtimer_woke = true;
            continue;
        }

        if (now >= hc->next_sched_tick) {
            u64 period = hc->tick_period;

            if (now - hc->next_sched_tick >= 8ULL * period)
                hc->next_sched_tick = now + period;
            else
                hc->next_sched_tick += period;
            sched_due = true;
        }

        __atomic_store_n(&hc->need_reprogram, 0u, __ATOMIC_RELAXED);
        vtimer_program_locked(hc);
        rt_spin_unlock(&hc->lock, d);
        break;
    }

    if (sched_due) {
        if (c == 0u)
            rt_ticks++;
        rt_tick_bookkeep();
    } else if (hrtimer_woke) {
        if (rt_higher_ready_than(rt_cur))
            rt_request_resched();
    }
}

void rt_hrtimer_setup(struct rt_hrtimer *ht, void (*fn)(struct rt_hrtimer *),
                      void *arg)
{
    ht->deadline_cycles = 0;
    ht->fn = fn;
    ht->arg = arg;
    ht->abs_real_ns = 0;
    ht->cpu = 0;
    ht->heap_idx = RT_HRTIMER_NONE;
    ht->state = RT_HRTIMER_IDLE;
    ht->clock_id = ES_CLOCK_MONOTONIC;
    ht->is_abstime = 0;
    ht->fired = 0;
}

static int hrtimer_arm_local(struct rt_hrtimer_cpu *hc, struct rt_hrtimer *ht)
{
    u64 d = rt_spin_lock(&hc->lock);
    int rc;

    if (ht->state == RT_HRTIMER_ARMED)
        heap_remove_locked(hc, ht);
    ht->fired = 0;
    rc = heap_push_locked(hc, ht);
    if (rc == 0) {
        ht->state = RT_HRTIMER_ARMED;
        if (hc->online)
            vtimer_program_locked(hc);
    }
    rt_spin_unlock(&hc->lock, d);
    return rc;
}

int rt_hrtimer_start_ns(struct rt_hrtimer *ht, u64 rel_ns)
{
    u64 d = rt_daif_save();
    u32 c = rt_cpu_id();
    u64 now = vtimer_now_ordered();
    u64 delta = rt_ns_to_cycles_ceil(rel_ns);
    int rc;

    ht->cpu = c;
    ht->clock_id = ES_CLOCK_MONOTONIC;
    ht->is_abstime = 0;
    ht->abs_real_ns = 0;
    ht->deadline_cycles = (now > (~0ULL) - delta) ? ~0ULL : (now + delta);
    rc = hrtimer_arm_local(&hr_cpu[c], ht);
    rt_daif_load(d);
    return rc;
}

void rt_hrtimer_cancel(struct rt_hrtimer *ht)
{
    for (;;) {
        u32 c = ht->cpu;
        struct rt_hrtimer_cpu *hc;
        u64 d;

        if (c >= RT_NCPU)
            return;
        hc = &hr_cpu[c];
        d = rt_spin_lock(&hc->lock);
        if (ht->state == RT_HRTIMER_RUNNING) {
            rt_spin_unlock(&hc->lock, d);
            __asm__ volatile("yield" ::: "memory");
            continue;
        }
        if (ht->state == RT_HRTIMER_ARMED) {
            heap_remove_locked(hc, ht);
            ht->state = RT_HRTIMER_IDLE;
            if (c == rt_cpu_id() && hc->online)
                vtimer_program_locked(hc);
        }
        rt_spin_unlock(&hc->lock, d);
        return;
    }
}

static void rt_hrtimer_clock_was_set(void)
{
    u32 c;

    for (c = 0; c < RT_NCPU; c++) {
        struct rt_hrtimer_cpu *hc = &hr_cpu[c];
        u64 d = rt_spin_lock(&hc->lock);
        bool changed = false;
        bool need_ipi = false;
        u32 i;

        for (i = 0; i < hc->count; i++) {
            struct rt_hrtimer *ht = hc->heap[i];

            if (ht->is_abstime && ht->clock_id == ES_CLOCK_REALTIME) {
                u64 real_now, now_cyc, delta;

                rt_time_read_snapshot(NULL, &real_now, &now_cyc);
                if (ht->abs_real_ns <= real_now) {
                    ht->deadline_cycles = now_cyc;
                } else {
                    delta = rt_ns_to_cycles_ceil(ht->abs_real_ns - real_now);
                    ht->deadline_cycles = (now_cyc > (~0ULL) - delta)
                                          ? ~0ULL : (now_cyc + delta);
                }
                changed = true;
            }
        }
        if (changed) {
            heap_rebuild_locked(hc);
            if (hc->online) {
                if (c == rt_cpu_id()) {
                    vtimer_program_locked(hc);
                } else {
                    __atomic_store_n(&hc->need_reprogram, 1u, __ATOMIC_RELEASE);
                    need_ipi = true;
                }
            }
        }
        rt_spin_unlock(&hc->lock, d);
        if (need_ipi)
            rt_ipi(c);
    }
}

static void hrtimer_wake_cb(struct rt_hrtimer *ht)
{
    rt_task_t *t = (rt_task_t *)ht->arg;

    __atomic_store_n(&ht->fired, 1u, __ATOMIC_RELEASE);
    if (t)
        rt_ready_push(t);
}

int rt_hrtimer_sleep_until(u64 deadline_cycles, u32 clock_id, u8 is_abstime,
                           u64 abs_real_ns)
{
    struct rt_hrtimer ht;
    rt_task_t *self = rt_cur;
    u64 d;

    if (vtimer_now_ordered() >= deadline_cycles)
        return 0;

    rt_hrtimer_setup(&ht, hrtimer_wake_cb, self);
    ht.deadline_cycles = deadline_cycles;
    ht.clock_id = (u8)clock_id;
    ht.is_abstime = is_abstime;
    ht.abs_real_ns = abs_real_ns;

    d = rt_daif_save();
    if (vtimer_now_ordered() >= deadline_cycles) {
        rt_daif_load(d);
        return 0;
    }
    ht.cpu = rt_cpu_id();
    self->wait_mask = 0;
    self->pend_deadline = 0;
    self->sig_intr = 0;
    self->wait_src = RT_WSRC_HRTIMER;
    rt_rdy_leave(self, RT_BLOCK);
    if (hrtimer_arm_local(&hr_cpu[ht.cpu], &ht) != 0) {
        self->wait_src = RT_WSRC_NONE;
        rt_ready_push(self);
        rt_daif_load(d);
        return -ES_EAGAIN;
    }
    rt_daif_load(d);

    for (;;) {
        if (__atomic_load_n(&ht.fired, __ATOMIC_ACQUIRE) || self->sig_intr)
            break;
        if (__atomic_load_n(&self->state, __ATOMIC_ACQUIRE) == RT_BLOCK)
            rt_sched();
        else
            break;
    }

    rt_hrtimer_cancel(&ht);
    self->wait_src = RT_WSRC_NONE;
    return self->sig_intr ? -ES_EINTR : 0;
}

static struct timer_slot *timer_find(const rt_timer_t *key)
{
    unsigned int i;

    for (i = 0; i < RT_TMAX; i++)
        if (timers[i].key == key)
            return &timers[i];
    return NULL;
}

void rt_timer_init(rt_timer_t *t, rt_timer_fn fn, void *arg)
{
    u64 d = rt_spin_lock(&timer_lock);
    struct timer_slot *slot = timer_find(t);

    if (slot)
        slot->key = NULL;
    t->fn = fn;
    t->arg = arg;
    rt_spin_unlock(&timer_lock, d);
}

int rt_timer_start(rt_timer_t *t, u64 ticks, int periodic, u64 generation)
{
    u64 d = rt_spin_lock(&timer_lock);
    struct timer_slot *slot = timer_find(t);
    int rc = -1;

    if (!slot)
        slot = timer_find(NULL);
    if (slot && t && t->fn && ticks) {
        slot->key = t;
        slot->callback = *t;
        slot->deadline = rt_ticks + ticks;
        slot->period = periodic ? ticks : 0;
        slot->generation = generation;
        rc = 0;
    }
    rt_spin_unlock(&timer_lock, d);
    return rc;
}

u64 rt_timer_deadline(const rt_timer_t *t)
{
    u64 d = rt_spin_lock(&timer_lock);
    struct timer_slot *slot = timer_find(t);
    u64 deadline = slot ? slot->deadline : 0;

    rt_spin_unlock(&timer_lock, d);
    return deadline;
}

void rt_timer_stop(rt_timer_t *t)
{
    u64 d = rt_spin_lock(&timer_lock);
    struct timer_slot *slot = timer_find(t);

    if (slot)
        slot->key = NULL;
    rt_spin_unlock(&timer_lock, d);
}

void rt_timer_tick(void)
{
    unsigned int i;

    for (i = 0; i < RT_TMAX; i++) {
        struct timer_slot *slot = &timers[i];
        rt_timer_t callback;
        u64 generation;
        u64 d = rt_spin_lock(&timer_lock);

        if (!slot->key || (s64)(rt_ticks - slot->deadline) < 0) {
            rt_spin_unlock(&timer_lock, d);
            continue;
        }
        callback = slot->callback;
        generation = slot->generation;
        if (slot->period)
            slot->deadline += slot->period;
        else
            slot->key = NULL;
        rt_spin_unlock(&timer_lock, d);
        /* A callback may stop its own periodic timer. */
        callback.fn(callback.arg, generation);
    }
}
