/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"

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
        if (rt_timeout_unpend_checked(t)) {
            t->pend_deadline = 0;
            t->sig_intr = 1;
            rt_ready_push(t);
        }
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
