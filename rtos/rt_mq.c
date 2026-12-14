/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"

#define MQ_NAME 16

struct rt_mq {
    u32 used;
    u32 users;
    char name[MQ_NAME];
    u32 count;
    u64 msg[RT_MQ_DEPTH];
    u8 prio[RT_MQ_DEPTH];
    rt_task_t *rx_h, *rx_t;
    rt_task_t *tx_h, *tx_t;
};

static struct rt_mq mqs[RT_MQ_MAX];

static struct rt_mq *mq_of(long mqd)
{
    if (mqd < 1 || mqd > RT_MQ_MAX || !mqs[mqd - 1].used)
        return NULL;
    return &mqs[mqd - 1];
}

static void mq_copy_str(char *dst, const char *src)
{
    int i;

    for (i = 0; i < MQ_NAME - 1 && src[i]; i++)
        dst[i] = src[i];
    dst[i] = '\0';
}

static int mq_streq(const char *a, const char *b)
{
    int i;

    for (i = 0; i < MQ_NAME; i++) {
        if (a[i] != b[i])
            return 1;
        if (a[i] == '\0')
            return 0;
    }
    return 0;
}

long rt_mq_open(const char *path)
{
    u32 i;

    if (!path)
        return -22;
    for (i = 0; i < RT_MQ_MAX; i++) {
        if (mqs[i].used && mq_streq(mqs[i].name, path) == 0) {
            mqs[i].users++;
            return (long)i + 1;
        }
    }
    for (i = 0; i < RT_MQ_MAX; i++) {
        if (!mqs[i].used) {
            mqs[i].used = 1;
            mqs[i].users = 1;
            mq_copy_str(mqs[i].name, path);
            mqs[i].count = 0;
            mqs[i].rx_h = mqs[i].rx_t = NULL;
            mqs[i].tx_h = mqs[i].tx_t = NULL;
            return (long)i + 1;
        }
    }
    return -12;
}

static void mq_insert(struct rt_mq *q, u64 val, u32 prio)
{
    u32 pos = q->count;

    while (pos > 0 && q->prio[pos - 1] < prio)
        pos--;
    {
        u32 j;

        for (j = q->count; j > pos; j--) {
            q->msg[j] = q->msg[j - 1];
            q->prio[j] = q->prio[j - 1];
        }
    }
    q->msg[pos] = val;
    q->prio[pos] = (u8)prio;
    q->count++;
}

long rt_mq_send(long mqd, u64 val, u32 prio)
{
    struct rt_mq *q = mq_of(mqd);
    u64 deadline = 0;

    if (!q)
        return -22;
    for (;;) {
        int got = 0;
        u64 d = rt_daif_save();

        if (q->count < RT_MQ_DEPTH) {
            mq_insert(q, val, prio);
            got = 1;
        } else {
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
        rt_sched();
        if (rt_cur->timed_out) {
            rt_pend_disarm(rt_cur);
            return -110;
        }
    }
}

/* sys_mq_receive bounds-checks uval before entering the queue. */
long rt_mq_receive_user(long mqd, void *uval, u64 ticks)
{
    struct rt_mq *q = mq_of(mqd);
    u64 deadline = (ticks == RT_WAIT_FOREVER) ? 0 : rt_ticks + ticks;

    if (!q)
        return -22;
    for (;;) {
        int got = 0;
        u64 d = rt_daif_save();

        if (q->count > 0) {
            u64 val = q->msg[0];
            u32 i;

            /* Commit the dequeue only after the user copy succeeds. */
            if (rt_copy_to_user(uval, &val, sizeof(val))) {
                rt_daif_load(d);
                rt_pend_disarm(rt_cur);
                rt_handoff(&q->rx_h, &q->rx_t);
                return -ES_EFAULT;
            }
            for (i = 1; i < q->count; i++) {
                q->msg[i - 1] = q->msg[i];
                q->prio[i - 1] = q->prio[i];
            }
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
            return -110;
        rt_sched();
        if (rt_cur->timed_out) {
            rt_pend_disarm(rt_cur);
            return -110;
        }
    }
}

long rt_mq_close(long mqd)
{
    struct rt_mq *q = mq_of(mqd);

    if (!q)
        return -22;
    if (q->users)
        q->users--;
    return 0;
}

long rt_mq_unlink(const char *path)
{
    u32 i;

    for (i = 0; i < RT_MQ_MAX; i++)
        if (mqs[i].used && mq_streq(mqs[i].name, path) == 0) {
            mqs[i].used = 0;
            return 0;
        }
    return -2;
}
