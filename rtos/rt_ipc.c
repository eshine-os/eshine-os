/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"

/* A wakeup lets a waiter retry. It does not reserve the resource. */

void rt_event_init(rt_event_t *e)
{
    unsigned int i;

    e->flags = 0;
    e->nw = 0;
    for (i = 0; i < RT_POOL_MAX; i++) {
        e->wait[i].t = NULL;
        e->wait[i].want = 0;
        e->wait[i].and_mode = 0;
    }
}

int rt_event_wait(rt_event_t *e, u32 want, int and_mode, u32 *got)
{
    for (;;) {
        int met = 0;
        u32 f = 0;
        u64 d = rt_daif_save();

        if (want == 0) {
            rt_daif_load(d);
            return -1;
        }
        f = e->flags & want;
        met = and_mode ? (f == want) : (f != 0u);
        if (met) {
            e->flags &= ~f;
            rt_daif_load(d);
            if (got)
                *got = f;
            return 0;
        }
        e->wait[e->nw].t = rt_cur;
        e->wait[e->nw].want = want;
        e->wait[e->nw].and_mode = and_mode;
        e->nw++;
        rt_cur->wait_src = RT_WSRC_NONE;
        rt_rdy_leave(rt_cur, RT_BLOCK);
        rt_daif_load(d);
        rt_sched();
        d = rt_daif_save();
        {
            unsigned int i;

            for (i = 0; i < e->nw; i++) {
                if (e->wait[i].t == rt_cur) {
                    e->wait[i] = e->wait[e->nw - 1];
                    e->nw--;
                    break;
                }
            }
        }
        rt_daif_load(d);
    }
}

void rt_event_set(rt_event_t *e, u32 bits)
{
    unsigned int i;
    int woke_higher = 0;
    u32 best = 0xffffffffu;
    u64 d = rt_daif_save();

    e->flags |= bits;
    for (i = 0; i < e->nw; ) {
        struct rt_event_waiter *w = &e->wait[i];
        u32 f = e->flags & w->want;
        int met = w->and_mode ? (f == w->want) : (f != 0u);

        if (met) {
            rt_ready_push(w->t);
            if (w->t->prio < rt_cur->prio)
                woke_higher = 1;
            if (w->t->prio < best)
                best = w->t->prio;
            e->wait[i] = e->wait[e->nw - 1];
            e->nw--;
        } else {
            i++;
        }
    }
    rt_daif_load(d);
    if (woke_higher && best < rt_cur->prio)
        rt_sched();
}

void rt_queue_init(rt_queue_t *q, u32 cap)
{
    q->head = 0;
    q->count = 0;
    q->cap = cap == 0 ? 1u : (cap > RT_QCAP ? RT_QCAP : cap);
    q->rx_h = q->rx_t = NULL;
    q->tx_h = q->tx_t = NULL;
}

int rt_queue_send_to(rt_queue_t *q, u64 msg, u64 ticks)
{
    u64 deadline = (ticks == RT_WAIT_FOREVER) ? 0 : rt_ticks + ticks;

    for (;;) {
        int got = 0;
        u64 d = rt_daif_save();

        if (q->count < q->cap) {
            q->buf[(q->head + q->count) % q->cap] = msg;
            q->count++;
            got = 1;
        } else if (ticks != 0) {
            rt_cur->wait_src = RT_WSRC_NONE;
            rt_cur->timed_out = 0;
            rt_cur->pend_deadline = deadline;
            rt_cur->pend_qh = &q->tx_h;
            rt_cur->pend_qt = &q->tx_t;
            __atomic_store_n(&rt_cur->pend_owner, NULL, __ATOMIC_RELEASE);
            rt_wq_push(&q->tx_h, &q->tx_t, rt_cur);
            rt_rdy_leave(rt_cur, RT_BLOCK);
        }
        rt_daif_load(d);
        if (got) {
            rt_handoff(&q->rx_h, &q->rx_t);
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

int rt_queue_recv_to(rt_queue_t *q, u64 *msg, u64 ticks)
{
    u64 deadline = (ticks == RT_WAIT_FOREVER) ? 0 : rt_ticks + ticks;

    for (;;) {
        int got = 0;
        u64 d = rt_daif_save();

        if (q->count > 0) {
            if (msg)
                *msg = q->buf[q->head];
            q->head = (q->head + 1) % q->cap;
            q->count--;
            got = 1;
        } else if (ticks != 0) {
            rt_cur->wait_src = RT_WSRC_NONE;
            rt_cur->timed_out = 0;
            rt_cur->pend_deadline = deadline;
            rt_cur->pend_qh = &q->rx_h;
            rt_cur->pend_qt = &q->rx_t;
            __atomic_store_n(&rt_cur->pend_owner, NULL, __ATOMIC_RELEASE);
            rt_wq_push(&q->rx_h, &q->rx_t, rt_cur);
            rt_rdy_leave(rt_cur, RT_BLOCK);
        }
        rt_daif_load(d);
        if (got) {
            rt_handoff(&q->tx_h, &q->tx_t);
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

int rt_queue_send(rt_queue_t *q, u64 msg)
{
    return rt_queue_send_to(q, msg, RT_WAIT_FOREVER);
}

int rt_queue_recv(rt_queue_t *q, u64 *msg)
{
    return rt_queue_recv_to(q, msg, RT_WAIT_FOREVER);
}
