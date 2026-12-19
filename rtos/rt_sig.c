/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"

#define RT_FUTEX_BUCKETS 16u

struct rt_futex_q {
    rt_task_t *head;
    rt_task_t *tail;
};

static struct rt_futex_q futex_q[RT_FUTEX_BUCKETS];

static struct rt_futex_q *fx_bucket(struct rt_proc *p, u64 va)
{
    u64 h = (u64)(unsigned long)p ^ (va >> 2);

    return &futex_q[h & (RT_FUTEX_BUCKETS - 1u)];
}

static void fx_disarm(void)
{
    rt_pend_disarm(rt_cur);
    rt_cur->fut_proc = NULL;
    rt_cur->fut_va = 0;
    rt_cur->fut_woken = 0;
    rt_cur->sig_intr = 0;
}

static long rt_futex_wait(struct rt_proc *p, u64 va, u32 expect, u64 ticks)
{
    struct rt_futex_q *b = fx_bucket(p, va);
    const void *word = (const void *)va;
    u64 deadline = (ticks == RT_WAIT_FOREVER) ? 0 : rt_ticks + ticks;
    u32 value;

    if (rt_get_user_u32(&value, word))
        return -14;
    if (value != expect)
        return -11;
    if (ticks == 0)
        return -11;
    for (;;) {
        u64 d = rt_daif_save();

        if (rt_get_user_u32(&value, word)) {
            fx_disarm();
            rt_daif_load(d);
            return -14;
        }
        /* Recheck before publishing the waiter. */
        if (value != expect) {
            fx_disarm();
            rt_daif_load(d);
            return 0;
        }
        rt_cur->timed_out = 0;
        rt_cur->sig_intr = 0;
        rt_cur->fut_woken = 0;
        rt_cur->wait_src = RT_WSRC_FUTX;
        rt_cur->pend_deadline = deadline;
        rt_cur->pend_qh = &b->head;
        rt_cur->pend_qt = &b->tail;
        __atomic_store_n(&rt_cur->pend_owner, NULL, __ATOMIC_RELEASE);
        rt_cur->fut_proc = p;
        rt_cur->fut_va = va;
        rt_wq_push(&b->head, &b->tail, rt_cur);
        rt_rdy_leave(rt_cur, RT_BLOCK);
        rt_daif_load(d);
        rt_sched();
        if (rt_cur->timed_out) {
            fx_disarm();
            return -110;
        }
        if (rt_cur->fut_woken) {
            fx_disarm();
            return 0;
        }
        if (rt_cur->sig_intr) {
            fx_disarm();
            return ES_ERESTARTSYS;
        }
    }
}

long rt_futex_wake_key(struct rt_proc *p, u64 va, u32 n)
{
    struct rt_futex_q *b = fx_bucket(p, va);
    rt_task_t *w, *pred = NULL, *hit = NULL;
    u32 cnt = 0;
    u64 d = rt_daif_save();

    w = b->head;
    while (w && cnt < n) {
        rt_task_t *nx = w->wq_next;

        if (w->state == RT_BLOCK && w->fut_proc == p &&
            w->fut_va == va) {
            if (pred)
                pred->wq_next = nx;
            else
                b->head = nx;
            if (b->tail == w)
                b->tail = pred;
            w->wq_next = NULL;
            w->pend_deadline = 0;
            w->fut_woken = 1;
            rt_ready_push(w);
            cnt++;
            hit = w;
        } else {
            pred = w;
        }
        w = nx;
    }
    rt_daif_load(d);
    if (hit && hit->prio < rt_cur->prio)
        rt_sched();
    return (long)cnt;
}

long rt_futex(struct rt_proc *p, u64 uaddr, u32 op, u32 val, u64 ticks)
{
    if (!p)
        return -22;
    switch (op) {
    case RT_FUTEX_WAIT:
        return rt_futex_wait(p, uaddr, val, ticks);
    case RT_FUTEX_WAKE:
        return rt_futex_wake_key(p, uaddr, val);
    default:
        return -38;
    }
}

int rt_sig_action(struct rt_proc *p, u32 sig, u64 handler, u64 restorer)
{
    if (!p || sig == 0 || sig >= RT_SIG_MAX)
        return -22;
    p->sig_hand[sig] = handler;
    p->sig_rest[sig] = restorer;
    return 0;
}

static void sig_wake_task_i(rt_task_t *t, int do_sched)
{
    u64 d;

    if (!t || t->state != RT_BLOCK)
        return;
    d = rt_daif_save();
    if (t->pend_qh && t->wait_src != RT_WSRC_MSG) {
        rt_timeout_unpend(t);
        t->pend_deadline = 0;
        t->sig_intr = 1;
        rt_ready_push(t);
    } else if (t->wait_mask) {
        t->wait_mask = 0;
        rt_ready_push(t);
    } else if (t->wait_src == RT_WSRC_HRTIMER) {
        t->sig_intr = 1;
        rt_ready_push(t);
    }
    rt_daif_load(d);
    if (do_sched && t->prio < rt_cur->prio)
        rt_sched();
}

static void sig_wake_task(rt_task_t *t)
{
    sig_wake_task_i(t, 1);
}

int rt_sig_kill(int pid, u32 sig)
{
    struct rt_proc *p = rt_proc_lookup(pid);

    if (sig == 0 || sig >= RT_SIG_MAX)
        return -22;
    if (!p)
        return -3;
    p->sig_pending |= 1u << sig;
    p->sig_val[sig] = 0;
    sig_wake_task(p->leader);
    return 0;
}

long rt_sig_queueinfo(long pid_or_tid, u32 sig, u64 value)
{
    struct rt_proc *p;
    rt_task_t *t;
    unsigned int idx;

    if (sig == 0 || sig >= RT_SIG_MAX)
        return -22;
    for (t = rt_ps_first(&idx); t; t = rt_ps_next(&idx))
        if (t->state != RT_FREE && t->state != RT_DEAD &&
            t->state != RT_CREATING && t->tid && t->tid == (u64)pid_or_tid) {
            /* A dead slot may still carry the TID of a live task. */
            t->sig_pending |= 1u << sig;
            t->sig_val = value;
            sig_wake_task(t);
            return 0;
        }
    p = rt_proc_lookup((int)pid_or_tid);
    if (!p)
        return -3;
    p->sig_pending |= 1u << sig;
    p->sig_val[sig] = value;
    sig_wake_task(p->leader);
    return 0;
}

long rt_sig_queueinfo_ctx(long pid_or_tid, u32 sig, u64 value)
{
    struct rt_proc *p;
    rt_task_t *t;
    unsigned int idx;

    if (sig == 0 || sig >= RT_SIG_MAX)
        return -22;
    for (t = rt_ps_first(&idx); t; t = rt_ps_next(&idx))
        if (t->state != RT_FREE && t->state != RT_DEAD &&
            t->state != RT_CREATING && t->tid && t->tid == (u64)pid_or_tid) {
            t->sig_pending |= 1u << sig;
            t->sig_val = value;
            sig_wake_task_i(t, 0);
            return 0;
        }
    p = rt_proc_lookup((int)pid_or_tid);
    if (!p)
        return -3;
    p->sig_pending |= 1u << sig;
    p->sig_val[sig] = value;
    sig_wake_task_i(p->leader, 0);
    return 0;
}

long rt_sig_timedwait(u32 sig, u64 ticks)
{
    struct rt_proc *p = rt_cur->proc;

    (void)ticks;
    if (sig == 0 || sig >= RT_SIG_MAX)
        return -22;
    if (!p)
        return -22;
    if (rt_cur->sig_pending & (1u << sig)) {
        rt_cur->sig_pending &= ~(1u << sig);
        rt_cur->sig_val = 0;
        return (long)sig;
    }
    if ((p->sig_pending & ~p->sig_blocked) & (1u << sig)) {
        p->sig_pending &= ~(1u << sig);
        p->sig_val[sig] = 0;
        return (long)sig;
    }
    return -11;
}

int rt_sig_deliver(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    u32 pend, sig;
    u64 val, rest;
    int taskface = 0;

    if (!p || p->sig_active)
        return 0;
    pend = p->sig_pending & ~p->sig_blocked;
    if (rt_cur->sig_pending & ~p->sig_blocked) {
        pend = rt_cur->sig_pending & ~p->sig_blocked;
        taskface = 1;
    }
    if (!pend)
        return 0;
    sig = 1;
    while (sig < RT_SIG_MAX && !(pend & (1u << sig)))
        sig++;
    if (taskface) {
        rt_cur->sig_pending &= ~(1u << sig);
        val = rt_cur->sig_val;
    } else {
        p->sig_pending &= ~(1u << sig);
        val = p->sig_val[sig];
    }
    if (!p->sig_hand[sig])
        return (int)(128 + sig);
    {
        u32 i;

        for (i = 0; i < 34; i++)
            p->sig_saved[i] = frame[i];
    }
    /*
     * Save SP_EL0 separately. Sigreturn bypasses the handler epilogue and the
     * exception frame has no user SP slot.
     */
    p->sig_saved_usp = rt_cur->usp;
    frame[0] = p->sig_hand[sig];
    frame[2] = sig;
    frame[4] = val;
    rest = p->sig_rest[sig];
    if (rest)
        frame[33] = rest;
    p->sig_active = 1;
    return 0;
}

long rt_sig_return(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    long x0;
    u32 i;

    if (!p || !p->sig_active)
        return -22;
    for (i = 0; i < 34; i++)
        frame[i] = p->sig_saved[i];
    rt_cur->usp = p->sig_saved_usp;
    p->sig_active = 0;
    if (p->sig_suspflag) {
        p->sig_blocked = p->sig_retmask;
        p->sig_suspflag = 0;
    }
    x0 = (long)frame[2];
    return x0;
}

void rt_sig_fork(struct rt_proc *pp, struct rt_proc *cp)
{
    u32 i;

    for (i = 0; i < RT_SIG_MAX; i++) {
        cp->sig_hand[i] = pp->sig_hand[i];
        cp->sig_rest[i] = pp->sig_rest[i];
    }
    cp->sig_blocked = pp->sig_blocked;
    cp->sig_pending = 0;
    cp->sig_active = 0;
}

struct rt_fx_poke {
    struct rt_proc *proc;
    u64 va;
    u64 delay;
};

static void fx_poker(void *arg)
{
    struct rt_fx_poke *pk = arg;

    rt_sleep_ticks(pk->delay);
    rt_futex_wake_key(pk->proc, pk->va, 1);
}

void rt_futex_poke(struct rt_proc *p, u64 va, u64 delay)
{
    static struct rt_fx_poke poke;

    poke.proc = p;
    poke.va = va;
    poke.delay = delay;
    if (!rt_task_create("fxpoke", fx_poker, &poke, 9))
        rt_puts("futex: poke spawn failed\n");
}
