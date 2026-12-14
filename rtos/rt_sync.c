/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"

void rt_wq_push(rt_task_t **head, rt_task_t **tail, rt_task_t *t)
{
    t->wq_next = NULL;
    if (!*head)
        *head = t;
    else
        (*tail)->wq_next = t;
    *tail = t;
}

static rt_task_t *wq_pop(rt_task_t **head, rt_task_t **tail)
{
    rt_task_t *t = *head;

    if (!t)
        return NULL;
    *head = t->wq_next;
    if (!*head)
        *tail = NULL;
    t->wq_next = NULL;
    return t;
}

void rt_handoff(rt_task_t **head, rt_task_t **tail)
{
    rt_task_t *w;
    u64 d = rt_daif_save();

    do {
        w = wq_pop(head, tail);
    } while (w && w->state != RT_BLOCK);
    /*
     * Move the waiter to the ready queue before unmasking IRQs so the timeout
     * path cannot wake it twice.
     */
    if (w)
        rt_ready_push(w);
    rt_daif_load(d);
    if (w && w->prio < rt_cur->prio)
        rt_sched();
}

void rt_pend_disarm(rt_task_t *t)
{
    t->pend_deadline = 0;
    t->pend_qh = NULL;
    t->pend_qt = NULL;
    __atomic_store_n(&t->pend_owner, NULL, __ATOMIC_RELEASE);
    t->timed_out = 0;
}

static bool unlink_waiter(rt_task_t *t)
{
    rt_task_t **head = t->pend_qh;
    rt_task_t *w = *head;
    rt_task_t *pred = NULL;

    while (w && w != t) {
        pred = w;
        w = w->wq_next;
    }
    if (!w)
        return false;
    if (pred)
        pred->wq_next = t->wq_next;
    else
        *head = t->wq_next;
    if (*t->pend_qt == t)
        *t->pend_qt = pred;
    t->wq_next = NULL;
    return true;
}

static void set_donor(rt_task_t *w, rt_task_t *owner)
{
    __atomic_store_n(&w->pend_owner, owner, __ATOMIC_RELEASE);
}

/* A concurrent give may have won after the tick sampled the deadline. */
static void mutex_unpend(rt_task_t *t, bool expired)
{
    rt_mutex_t *m = __atomic_load_n(&t->pend_mutex, __ATOMIC_ACQUIRE);
    u64 d;

    if (!m)
        return;
    d = rt_spin_lock(&m->lock);
    if (__atomic_load_n(&t->pend_mutex, __ATOMIC_RELAXED) == m && (!expired ||
        (t->state == RT_BLOCK && t->pend_deadline &&
         (s64)(rt_ticks - t->pend_deadline) >= 0)) && unlink_waiter(t)) {
        set_donor(t, NULL);
        __atomic_store_n(&t->pend_mutex, NULL, __ATOMIC_RELEASE);
        t->pend_deadline = 0;
        if (m->owner)
            rt_pi_refresh(m->owner, RT_NPRIO);
        if (expired) {
            t->timed_out = 1;
            rt_ready_push(t);
        }
    }
    rt_spin_unlock(&m->lock, d);
}

void rt_mutex_timeout(rt_task_t *t)
{
    mutex_unpend(t, true);
}

void rt_timeout_unpend(rt_task_t *t)
{
    if (t->wait_src == RT_WSRC_MUT)
        mutex_unpend(t, false);
    else if (t->pend_qh)
        unlink_waiter(t);
}

void rt_sem_init(rt_sem_t *s, long init)
{
    s->count = init;
    s->wq_head = NULL;
    s->wq_tail = NULL;
}

/*
 * Use the original deadline on retry. Check and enqueue in one critical
 * section to avoid losing a concurrent give.
 */
long rt_sem_take_to(rt_sem_t *s, u64 ticks)
{
    u64 deadline = (ticks == RT_WAIT_FOREVER) ? 0 : rt_ticks + ticks;

    for (;;) {
        int got = 0;
        u64 d = rt_daif_save();

        if (s->count > 0) {
            s->count--;
            got = 1;
        } else if (ticks != 0) {
            rt_cur->wait_src = RT_WSRC_SEM;
            rt_cur->timed_out = 0;
            rt_cur->pend_deadline = deadline;
            rt_cur->pend_qh = &s->wq_head;
            rt_cur->pend_qt = &s->wq_tail;
            __atomic_store_n(&rt_cur->pend_owner, NULL, __ATOMIC_RELEASE);
            rt_wq_push(&s->wq_head, &s->wq_tail, rt_cur);
            rt_rdy_leave(rt_cur, RT_BLOCK);
        }
        rt_daif_load(d);
        if (got) {
            rt_pend_disarm(rt_cur);
            return 0;
        }
        if (ticks == 0)
            return RT_TIMEOUT;
        rt_sched();
        if (rt_cur->timed_out) {
            rt_pend_disarm(rt_cur);
            return RT_TIMEOUT;
        }
    }
}

long rt_sem_take(rt_sem_t *s)
{
    return rt_sem_take_to(s, RT_WAIT_FOREVER);
}

long rt_sem_give(rt_sem_t *s)
{
    u64 d = rt_daif_save();

    s->count++;
    rt_daif_load(d);
    rt_handoff(&s->wq_head, &s->wq_tail);
    return 0;
}

void rt_mutex_init(rt_mutex_t *m)
{
    m->lock = 0;
    m->owner = NULL;
    m->nest = 0;
    m->wq_head = NULL;
    m->wq_tail = NULL;
}

long rt_mutex_take_to(rt_mutex_t *m, u64 ticks)
{
    u64 deadline = (ticks == RT_WAIT_FOREVER) ? 0 : rt_ticks + ticks;

    for (;;) {
        int got = 0;
        u64 d = rt_spin_lock(&m->lock);

        if (m->owner == NULL) {
            m->owner = rt_cur;
            m->nest = 1;
            for (rt_task_t *w = m->wq_head; w; w = w->wq_next)
                set_donor(w, rt_cur);
            rt_pi_refresh(rt_cur, RT_NPRIO);
            got = 1;
        } else if (m->owner == rt_cur) {
            m->nest++;
            got = 1;
        } else if (ticks != 0) {
            rt_cur->wait_src = RT_WSRC_MUT;
            rt_cur->timed_out = 0;
            rt_cur->pend_deadline = deadline;
            rt_cur->pend_qh = &m->wq_head;
            rt_cur->pend_qt = &m->wq_tail;
            __atomic_store_n(&rt_cur->pend_mutex, m, __ATOMIC_RELEASE);
            set_donor(rt_cur, m->owner);
            rt_wq_push(&m->wq_head, &m->wq_tail, rt_cur);
            rt_rdy_leave(rt_cur, RT_BLOCK);
            rt_pi_refresh(m->owner, RT_NPRIO);
        }
        rt_spin_unlock(&m->lock, d);
        if (got) {
            rt_pend_disarm(rt_cur);
            return 0;
        }
        if (ticks == 0)
            return RT_TIMEOUT;
        rt_sched();
        if (rt_cur->timed_out) {
            rt_pend_disarm(rt_cur);
            return RT_TIMEOUT;
        }
    }
}

long rt_mutex_take(rt_mutex_t *m)
{
    return rt_mutex_take_to(m, RT_WAIT_FOREVER);
}

long rt_mutex_give(rt_mutex_t *m)
{
    rt_task_t *w;
    bool resched = false;
    u64 d = rt_spin_lock(&m->lock);

    if (m->owner != rt_cur) {
        rt_spin_unlock(&m->lock, d);
        return -1;
    }
    if (--m->nest > 0) {
        rt_spin_unlock(&m->lock, d);
        return 0;
    }
    /*
     * Detach every donation on this mutex before recomputing the former
     * owner. Other held mutexes keep their donations.
     */
    m->owner = NULL;
    for (w = m->wq_head; w; w = w->wq_next)
        set_donor(w, NULL);
    rt_pi_refresh(rt_cur, RT_NPRIO);
    w = wq_pop(&m->wq_head, &m->wq_tail);
    if (w) {
        if (w->cpu == rt_cpu_id() &&
            __atomic_load_n(&w->prio, __ATOMIC_RELAXED) <
            __atomic_load_n(&rt_cur->prio, __ATOMIC_RELAXED))
            resched = true;
        __atomic_store_n(&w->pend_mutex, NULL, __ATOMIC_RELEASE);
        w->pend_deadline = 0;
        rt_ready_push(w);
    }
    if (!resched && rt_higher_ready_than(rt_cur))
        resched = true;
    rt_spin_unlock(&m->lock, d);
    if (resched)
        rt_sched();
    return 0;
}
