/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"

static rt_task_t *rdy_head[RT_NCPU][RT_NPRIO];
static rt_task_t *rdy_tail[RT_NCPU][RT_NPRIO];
static u32 rdy_map[RT_NCPU];
static unsigned long rdy_lk[RT_NCPU];
static int need_switch[RT_NCPU];
static volatile unsigned long ipi_rx_count[RT_NCPU];
volatile unsigned int rt_ipi_echo;

u64 rt_daif_save(void)
{
    u64 d;

    __asm__ volatile("mrs %0, daif\n\t"
                     "msr daifset, #2" : "=r"(d) :: "memory");
    return d;
}

void rt_daif_load(u64 d)
{
    __asm__ volatile("msr daif, %0" :: "r"(d) : "memory");
}

u64 rt_spin_lock(unsigned long *lk)
{
    u64 d = rt_daif_save();

    for (;;) {
        unsigned long v, ok;

        __asm__ volatile("ldaxr %0, [%1]" : "=r"(v) : "r"(lk) : "memory");
        if (!v) {
            __asm__ volatile("stxr %w0, %2, [%1]"
                             : "=&r"(ok) : "r"(lk), "r"(1UL) : "memory");
            if (!ok)
                return d;
            continue; /* failed exclusive store has no live monitor */
        }
        __asm__ volatile("wfe");
    }
}

void rt_spin_unlock(unsigned long *lk, u64 d)
{
    __asm__ volatile("stlr %0, [%1]" :: "r"(0UL), "r"(lk) : "memory");
    __asm__ volatile("sev");
    rt_daif_load(d);
}

void rt_ipi(u32 cpu)
{
    u64 val = 1ULL << cpu;

    if (cpu != rt_cpu_id())
        __asm__ volatile("dsb ishst\n\t"
                         "msr icc_sgi1r_el1, %0\n\t"
                         "isb" :: "r"(val) : "memory");
}

void rt_resched_ipi(void)
{
    u32 me = rt_cpu_id();

    ipi_rx_count[me]++;
    rt_vtimer_reprogram_local();
    if (rt_ipi_echo && me == 1u)
        rt_ipi(0);
    need_switch[me] = 1;
}

unsigned long rt_ipi_rx(u32 cpu)
{
    return ipi_rx_count[cpu];
}

/* A migration publishes a new owner only while detached. A waiter
 * that sampled the old CPU must reacquire the new queue before mutation. */
static u64 lock_owner(rt_task_t *t, u32 *cpu)
{
    for (;;) {
        u32 c = __atomic_load_n(&t->cpu, __ATOMIC_ACQUIRE);
        u64 d = rt_spin_lock(&rdy_lk[c]);

        if (__atomic_load_n(&t->cpu, __ATOMIC_ACQUIRE) == c) {
            *cpu = c;
            return d;
        }
        rt_spin_unlock(&rdy_lk[c], d);
    }
}

static void enqueue_locked(rt_task_t *t, int set_ready)
{
    u32 c = t->cpu;
    u32 p = t->prio;

    /*
     * Idle tasks run only when the ready queue is empty. Never enqueue them.
     */
    if (!rt_task_in_pool(t) || t->state == RT_DEAD || t->state == RT_FREE)
        return;
    if (t->stop && t->parked)
        return;
    if (set_ready)
        t->state = RT_READY;
    t->next = NULL;
    if (!rdy_head[c][p])
        rdy_head[c][p] = t;
    else
        rdy_tail[c][p]->next = t;
    rdy_tail[c][p] = t;
    rdy_map[c] |= 1u << p;
}

static void rdy_enqueue_core(rt_task_t *t, int set_ready)
{
    u32 c;
    u64 d = lock_owner(t, &c);

    /* A second wake must not duplicate a ready entry or a RUN token. */
    if (set_ready) {
        if (!t->stop && t->state != RT_READY && t->state != RT_RUN)
            enqueue_locked(t, 1);
    } else if (t->state == RT_RUN) {
        enqueue_locked(t, 0);
    }
    rt_spin_unlock(&rdy_lk[c], d);
}

void rt_ready_push(rt_task_t *t)
{
    rdy_enqueue_core(t, 1);
    if (t->cpu != rt_cpu_id())
        rt_ipi(t->cpu);
}

/*
 * CPU0 scans both queues. Recheck the deadline under the publishing CPU's
 * lock before waking a task that may already have slept again.
 */
void rt_wake_sleeping(rt_task_t *t)
{
    u32 c;
    u64 d = lock_owner(t, &c);
    bool due = !t->stop && t->cpu == c && t->state == RT_SLEEP &&
               (s64)(rt_ticks - t->wake_tick) >= 0;

    if (due)
        enqueue_locked(t, 1);
    rt_spin_unlock(&rdy_lk[c], d);
    if (due && c != rt_cpu_id())
        rt_ipi(c);
}

rt_task_t *rt_pick_ready(void)
{
    u32 c = rt_cpu_id();
    u32 p;
    rt_task_t *t;
    u64 d;

    d = rt_spin_lock(&rdy_lk[c]);
    if (!rdy_map[c]) {
        rt_spin_unlock(&rdy_lk[c], d);
        return NULL;
    }
    p = (u32)__builtin_ctz(rdy_map[c]);
    t = rdy_head[c][p];
    rdy_head[c][p] = t->next;
    t->next = NULL;
    if (!rdy_head[c][p]) {
        rdy_tail[c][p] = NULL;
        rdy_map[c] &= ~(1u << p);
    }
    if (t->state == RT_DEAD || t->state == RT_FREE) {
        rt_spin_unlock(&rdy_lk[c], d);
        rt_panic("zombie picked (rdy corruption)", (unsigned)rt_task_slot(t));
    }
    /* A selected frame is owned even before rt_cur is installed. */
    t->parked = 0;
    t->state = RT_RUN;
    rt_spin_unlock(&rdy_lk[c], d);
    return t;
}

/* A priority change can leave the task on its old queue. */
static bool unlink_locked(rt_task_t *t)
{
    u32 c = t->cpu;
    u32 p;

    for (p = 0; p < RT_NPRIO; p++) {
        rt_task_t *cur = rdy_head[c][p], *prev = NULL;

        while (cur) {
            if (cur == t) {
                if (prev)
                    prev->next = t->next;
                else
                    rdy_head[c][p] = t->next;
                if (rdy_tail[c][p] == t)
                    rdy_tail[c][p] = prev;
                t->next = NULL;
                if (rdy_head[c][p] == t)
                    rdy_head[c][p] = NULL;
                if (!rdy_head[c][p])
                    rdy_map[c] &= ~(1u << p);
                return true;
            }
            prev = cur;
            cur = cur->next;
        }
    }
    return false;
}

/*
 * Wait metadata is prepared before publishing the state. The token and state
 * must change together, including when another CPU audits this queue.
 */
void rt_rdy_leave(rt_task_t *t, u32 state)
{
    u32 c;
    u64 d = lock_owner(t, &c);

    unlink_locked(t);
    t->state = state;
    rt_spin_unlock(&rdy_lk[c], d);
}

/*
 * Acquire the mutex lock before the run queue lock. Only direct waiters
 * donate priority. Pass RT_NPRIO to preserve the base priority.
 */
static void pi_refresh_one(rt_task_t *t, u32 base, int nice)
{
    u32 c;
    u64 d = lock_owner(t, &c);
    rt_task_t *pool = rt_pool_base();
    u32 prio;
    bool notify = false;

    if (base < RT_NPRIO) {
        t->base_prio = base;
        __atomic_store_n(&t->nice, nice, __ATOMIC_RELAXED);
    }
    prio = t->base_prio;
    for (u32 i = 0; i < RT_POOL_MAX; i++) {
        rt_task_t *w = &pool[i];

        if (__atomic_load_n(&w->pend_owner, __ATOMIC_ACQUIRE) == t) {
            u32 donated = __atomic_load_n(&w->prio, __ATOMIC_RELAXED);

            if (donated < prio)
                prio = donated;
        }
    }
    if (t->prio != prio) {
        bool linked = unlink_locked(t);

        __atomic_store_n(&t->prio, prio, __ATOMIC_RELAXED);
        if (linked)
            enqueue_locked(t, 0); /* preserve a running task's return token */
        notify = c != rt_cpu_id() && (linked || t->state == RT_RUN);
    }
    rt_spin_unlock(&rdy_lk[c], d);
    if (notify)
        rt_ipi(c);
}

/* Never nest ready locks. Bound a cyclic dependency by the task pool. */
static void pi_refresh_chain(rt_task_t *t, u32 base, int nice)
{
    for (u32 depth = 0; t && depth < RT_POOL_MAX; depth++) {
        if (t->state == RT_FREE || t->state == RT_DEAD)
            break;
        pi_refresh_one(t, base, nice);
        base = RT_NPRIO;
        t = __atomic_load_n(&t->pend_owner, __ATOMIC_ACQUIRE);
    }
}

void rt_pi_refresh(rt_task_t *t, u32 base)
{
    pi_refresh_chain(t, base, rt_nice_from_base(base));
}

void rt_set_nice(rt_task_t *t, int nice)
{
    /* Round away from zero to keep the existing queue assignments. */
    int offset = nice < 0 ? (nice - 1) / 2 : (nice + 1) / 2;

    pi_refresh_chain(t, 16 + offset, nice);
}

bool rt_rdy_orphan(rt_task_t *t)
{
    u32 c;
    u64 d = lock_owner(t, &c);
    bool orphan = false;

    if (t->cpu == c && t->state == RT_READY) {
        rt_task_t *cur = rdy_head[c][t->prio];

        for (u32 i = 0; cur && cur != t && i < RT_POOL_MAX; i++)
            cur = cur->next;
        orphan = cur != t;
    }
    rt_spin_unlock(&rdy_lk[c], d);
    return orphan;
}

static int audit_locked(u32 c, int *c_out, int *p_out, unsigned long *v1,
                        unsigned long *v2)
{
    rt_task_t *pool_lo = rt_pool_base();
    rt_task_t *pool_hi = pool_lo + RT_POOL_MAX;
    u32 p;

    for (p = 0; p < RT_NPRIO; p++) {
        rt_task_t *h = rdy_head[c][p];
        rt_task_t *cur, *prev = NULL;
        u32 steps = 0;

        if (h && (h < pool_lo || h >= pool_hi)) {
            *c_out = (int)c; *p_out = (int)p;
            *v1 = (unsigned long)h; *v2 = 0;
            return 1;
        }
        if (!h) {
            if (rdy_tail[c][p]) {
                *c_out = (int)c; *p_out = (int)p;
                *v1 = (unsigned long)rdy_tail[c][p]; *v2 = 0;
                return 2;
            }
            continue;
        }
        for (cur = h; cur; cur = cur->next) {
            if (cur < pool_lo || cur >= pool_hi) {
                *c_out = (int)c; *p_out = (int)p;
                *v1 = (unsigned long)cur; *v2 = (unsigned long)prev;
                return 3;
            }
            if (cur->cpu != c || cur->prio != p ||
                (cur->state != RT_READY && cur->state != RT_RUN)) {
                *c_out = (int)c; *p_out = (int)p;
                *v1 = (unsigned long)cur;
                *v2 = (u64)cur->state;
                return 4;
            }
            prev = cur;
            if (++steps > RT_POOL_MAX + 1) {
                *c_out = (int)c; *p_out = (int)p;
                *v1 = (unsigned long)cur; *v2 = steps;
                return 5;
            }
        }
        if (prev != rdy_tail[c][p]) {
            *c_out = (int)c; *p_out = (int)p;
            *v1 = (unsigned long)rdy_tail[c][p];
            *v2 = (unsigned long)prev;
            return 6;
        }
    }
    return 0;
}

int rt_rdy_audit(int *c_out, int *p_out, unsigned long *v1, unsigned long *v2)
{
    for (u32 c = 0; c < RT_NCPU; c++) {
        u64 d = rt_spin_lock(&rdy_lk[c]);
        int err = audit_locked(c, c_out, p_out, v1, v2);

        rt_spin_unlock(&rdy_lk[c], d);
        if (err)
            return err;
    }
    return 0;
}

/* Requeue the running task without changing its state. */
void rt_ready_requeue(rt_task_t *t)
{
    rdy_enqueue_core(t, 0);
}

void rt_preempt_requeue(rt_task_t *t)
{
    u32 c;
    u64 d = lock_owner(t, &c);

    unlink_locked(t);
    enqueue_locked(t, 1);
    rt_spin_unlock(&rdy_lk[c], d);
}

int rt_higher_ready_than(rt_task_t *cur)
{
    u32 c = rt_cpu_id();
    u64 d = rt_spin_lock(&rdy_lk[c]);
    u32 map = rdy_map[c];
    u32 cur_prio = __atomic_load_n(&cur->prio, __ATOMIC_RELAXED);
    int higher = map && (u32)__builtin_ctz(map) < cur_prio;

    rt_spin_unlock(&rdy_lk[c], d);
    return higher;
}

/* Only a cooperative boundary can abandon a syscall stack. An EL1
 * interrupt may have saved a frame in the middle of a resource update. */
bool rt_stop_member(rt_task_t *t)
{
    u32 c;
    u64 d = lock_owner(t, &c);
    bool safe;

    __atomic_store_n(&t->stop, 1, __ATOMIC_RELEASE);
    safe = t->parked || t->state == RT_DEAD;
    if (safe && t->state != RT_DEAD) {
        unlink_locked(t);
        t->state = RT_BLOCK;
    }
    rt_spin_unlock(&rdy_lk[c], d);
    for (u32 i = 0; i < RT_NCPU; i++)
        if (__atomic_load_n(&rt_cur_arr[i], __ATOMIC_ACQUIRE) == t)
            safe = false;
    if (!safe)
        rt_ipi(c);
    return safe;
}

static void leave_cooperative(rt_task_t *t)
{
    u32 c;
    u64 d = lock_owner(t, &c);

    t->parked = 1;
    if (t->stop || t->state == RT_RUN) {
        unlink_locked(t);
        if (t->stop)
            t->state = RT_BLOCK;
        else
            enqueue_locked(t, 1);
    }
    rt_spin_unlock(&rdy_lk[c], d);
}

/* Only the owner migrates, at EL0 return. Ready tasks first dispatch on
 * their owner, sleepers first complete their original wake/cancel path.
 * The idle frame provides a private stack for the detached handoff. */
rt_task_t *rt_handoff[RT_NCPU];

void rt_migrate_current(void)
{
    rt_task_t *t = rt_cur;
    u32 c = rt_cpu_id();

    if (__atomic_load_n(&t->target_cpu, __ATOMIC_ACQUIRE) == c)
        return;
    rt_fp_release_cpu(t);
    rt_rdy_leave(t, RT_RUN);
    rt_handoff[c] = t;
    rt_switch_to(rt_idle_task(c), rt_daif_save());
}

/* Called on the idle stack, with the old TTBR retired and IRQs masked. */
void rt_finish_handoff(rt_task_t *t)
{
    u32 c;
    u64 d = lock_owner(t, &c);
    u32 dest = __atomic_load_n(&t->target_cpu, __ATOMIC_ACQUIRE);

    rt_handoff[c] = NULL;
    __atomic_store_n(&t->cpu, dest, __ATOMIC_RELEASE);
    rt_spin_unlock(&rdy_lk[c], d);
    rt_preempt_requeue(t);
    rt_ipi(dest);
}

void rt_sched(void)
{
    rt_task_t *next;
    u64 d;

    for (;;) {
        /*
         * Keep IRQs masked from selection through the switch. A tick in
         * between could strand the selected task off the ready queue.
         */
        d = rt_daif_save();
        if (__atomic_load_n(&rt_cur->stop, __ATOMIC_ACQUIRE))
            rt_rdy_leave(rt_cur, RT_BLOCK);
        next = rt_pick_ready();
        if (!next && rt_task_in_pool(rt_cur) && rt_cur->state != RT_RUN)
            next = rt_idle_task(rt_cpu_id());
        if (!next) {
            if (rt_task_in_pool(rt_cur) && rt_cur->state == RT_RUN) {
                rt_daif_load(d);
                return;
            }
            rt_daif_load(d);
            __asm__ volatile("wfi\n\t"
                             "nop\n\t"
                             "nop" ::: "memory");
            continue;
        }
        if (next == rt_cur) {
            rt_ready_requeue(next);
            rt_daif_load(d);
            return;
        }
        next->state = RT_RUN;
        if (rt_task_in_pool(rt_cur))
            leave_cooperative(rt_cur);
        rt_switch_to(next, d);
        return;
    }
}

u64 rt_x30_probe[3];
#ifdef RT_TRACE_RETURN
u64 rt_resume_ring[64][4];
u32 rt_resume_ring_idx;
u64 ghost_ring[16][4];
u32 ghost_ring_idx;
static unsigned long ghost_lk;
#endif

static bool slice_preempt_locked(rt_task_t *t, u32 c)
{
    u64 d = rt_spin_lock(&rdy_lk[c]);
    u32 prio = __atomic_load_n(&t->prio, __ATOMIC_RELAXED);
    bool preempt = false;

    if (t->cpu == c && t->state == RT_RUN && rdy_head[c][prio]) {
        unlink_locked(t);
        enqueue_locked(t, 1);
        preempt = true;
    }
    rt_spin_unlock(&rdy_lk[c], d);
    return preempt;
}

void rt_tick_bookkeep(void)
{
    rt_task_t *t;
    u32 c = rt_cpu_id();
#ifdef RT_TRACE_RETURN
    {
        u64 sel, el1, tp, gd;
        u32 slot;

        __asm__ volatile("mrs %0, spsel" : "=r"(sel));
        __asm__ volatile("msr spsel, #1");
        __asm__ volatile("mov %0, sp" : "=r"(el1));
        __asm__ volatile("msr spsel, %0" :: "r"(sel));
        __asm__ volatile("mrs %0, tpidr_el1" : "=r"(tp));
        gd = rt_spin_lock(&ghost_lk);
        slot = ghost_ring_idx++ & 15u;
        ghost_ring[slot][0] = el1;
        ghost_ring[slot][1] = sel;
        ghost_ring[slot][2] = tp;
        ghost_ring[slot][3] = rt_ticks;
        rt_spin_unlock(&ghost_lk, gd);
    }
#endif

    need_switch[c] = 0;
    /* Only CPU 0 scans sleepers to avoid duplicate wakeups. */
    if (c == 0) {
        char *lim = rt_cur_stack_limit();
        char *sp = rt_cur_sp();

        if (lim && sp < lim + RT_GUARD_LINE && !rt_cur->low_warned) {
            char line[96];
            u64 m = (u64)(sp - lim);
            unsigned int n = 0, i = sizeof(line) - 1, j;

            line[i] = '\0';
            do {
                line[--i] = (char)('0' + (m % 10));
                m /= 10;
            } while (m);
            while (n < i && "stk: lowmargin "[n]) {
                line[n] = "stk: lowmargin "[n];
                n++;
            }
            for (j = 0; rt_cur->name[j] && n < sizeof(line) - 2; j++)
                line[n++] = rt_cur->name[j];
            line[n++] = ' ';
            for (j = i; line[j] && n < sizeof(line) - 2; j++)
                line[n++] = line[j];
            line[n++] = '\n';
            line[n] = '\0';
            rt_cur->low_warned = 1;
            rt_puts(line);
        }
        rt_task_wake_sleepers();
        rt_timer_tick();
    }
    t = rt_cur;
    if (t->state == RT_RUN && t->slice_left > 0) {
        t->slice_left--;
        if (t->slice_left == 0) {
            t->slice_left = RT_SLICE;
            if (slice_preempt_locked(t, c))
                need_switch[c] = 1;
        }
    }
    if (rt_higher_ready_than(t))
        need_switch[c] = 1;
    if (rt_cpart_tick(t))
        need_switch[c] = 1;
}

int rt_need_switch(void)
{
    return need_switch[rt_cpu_id()];
}

void rt_request_resched(void)
{
    need_switch[rt_cpu_id()] = 1;
}

void rt_clear_need_switch(void)
{
    need_switch[rt_cpu_id()] = 0;
}
