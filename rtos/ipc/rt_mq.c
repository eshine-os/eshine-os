/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"

#define MQ_NAME 16

struct rt_mq {
    unsigned long lock;
    u32 used;
    u32 users;
    char name[MQ_NAME];
    u32 count;
    u32 reserved; /* one-based index while a receiver copies to EL0 */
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
    if (pos < q->reserved)
        q->reserved++;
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
        u64 d = rt_spin_lock(&q->lock);

        if (q->count < RT_MQ_DEPTH) {
            mq_insert(q, val, prio);
            got = 1;
        } else {
            rt_wait_locked(&q->lock, &q->tx_h, &q->tx_t, RT_WSRC_NONE, deadline);
        }
        bool preempt = got && !q->reserved && rt_wake_one_locked(&q->rx_h, &q->rx_t);
        rt_spin_unlock(&q->lock, d);
        if (got) {
            if (preempt)
                rt_sched();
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
        u64 d = rt_spin_lock(&q->lock);

        if (q->count && !q->reserved) {
            u64 val = q->msg[0];
            bool preempt = false;

            /* A higher-priority insertion may move the reserved item. */
            q->reserved = 1;
            rt_spin_unlock(&q->lock, d);
            int failed = rt_copy_to_user(uval, &val, sizeof(val));
            d = rt_spin_lock(&q->lock);
            if (!failed) {
                for (u32 i = q->reserved; i < q->count; i++) {
                    q->msg[i - 1] = q->msg[i];
                    q->prio[i - 1] = q->prio[i];
                }
                q->count--;
                preempt = rt_wake_one_locked(&q->tx_h, &q->tx_t);
            }
            q->reserved = 0;
            if (q->count)
                preempt |= rt_wake_one_locked(&q->rx_h, &q->rx_t);
            rt_spin_unlock(&q->lock, d);
            rt_pend_disarm(rt_cur);
            if (preempt)
                rt_sched();
            return failed ? -ES_EFAULT : 0;
        }
        if (ticks)
            rt_wait_locked(&q->lock, &q->rx_h, &q->rx_t, RT_WSRC_NONE, deadline);
        rt_spin_unlock(&q->lock, d);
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
            u64 d = rt_spin_lock(&mqs[i].lock);

            if (mqs[i].reserved || mqs[i].rx_h || mqs[i].tx_h) {
                rt_spin_unlock(&mqs[i].lock, d);
                return -ES_EAGAIN;
            }
            mqs[i].used = 0;
            rt_spin_unlock(&mqs[i].lock, d);
            return 0;
        }
    return -2;
}
