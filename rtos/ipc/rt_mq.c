/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"

struct rt_mq {
    unsigned long lock;
    rt_task_t *receiver;
    u32 users;
    char name[RT_MQ_NAME];
    u32 count;
    u32 reserved; /* one-based index while a receiver copies to EL0 */
    u64 msg[RT_MQ_DEPTH];
    u8 prio[RT_MQ_DEPTH];
    rt_task_t *rx_h, *rx_t;
    rt_task_t *tx_h, *tx_t;
};

static struct rt_mq mqs[RT_MQ_MAX];

/* Names, descriptors and active calls share one lifetime lock. A queue
 * is reusable only when unnamed and unreferenced. Never nest queue locks. */
static unsigned long registry;
static long next_id;

static int mq_slot(struct rt_proc *p, long id)
{
    if (p)
        for (int i = 0; i < RT_MQ_MAX; i++)
            if (p->mq[i].id == id)
                return i;
    return -1;
}

static struct rt_mq *mq_get(long id)
{
    struct rt_proc *p = rt_cur->proc;
    struct rt_mq *q = NULL;
    u64 d = rt_spin_lock(&registry);
    int i = id > 0 ? mq_slot(p, id) : -1;

    if (i >= 0) {
        q = p->mq[i].queue;
        q->users++;
        rt_cur->mq_active = q;
    }
    rt_spin_unlock(&registry, d);
    return q;
}

static void mq_put(rt_task_t *t)
{
    u64 d = rt_spin_lock(&registry);

    t->mq_active->users--;
    t->mq_active = NULL;
    rt_spin_unlock(&registry, d);
}

/* Group exit has stopped the member and removed its pending wait. */
void rt_mq_abandon(rt_task_t *t)
{
    struct rt_mq *q = t->mq_active;

    if (q) {
        u64 d = rt_spin_lock(&q->lock);

        if (q->receiver == t) {
            q->reserved = 0;
            q->receiver = NULL;
        }
        if (q->count && !q->reserved)
            rt_wake_one_locked(&q->rx_h, &q->rx_t);
        if (q->count < RT_MQ_DEPTH)
            rt_wake_one_locked(&q->tx_h, &q->tx_t);
        rt_spin_unlock(&q->lock, d);
        mq_put(t);
    }
}

void rt_mq_fork(struct rt_proc *parent, struct rt_proc *child)
{
    u64 d = rt_spin_lock(&registry);

    for (int i = 0; i < RT_MQ_MAX; i++) {
        child->mq[i] = parent->mq[i];
        if (child->mq[i].id)
            child->mq[i].queue->users++;
    }
    rt_spin_unlock(&registry, d);
}

static void mq_drop(struct rt_proc *p, int i)
{
    p->mq[i].queue->users--;
    p->mq[i].queue = NULL;
    p->mq[i].id = 0;
}

void rt_mq_exit(struct rt_proc *p)
{
    u64 d = rt_spin_lock(&registry);

    for (int i = 0; i < RT_MQ_MAX; i++)
        if (p->mq[i].id)
            mq_drop(p, i);
    rt_spin_unlock(&registry, d);
}

static void mq_copy_str(char *dst, const char *src)
{
    int i;

    for (i = 0; i < RT_MQ_NAME - 1 && src[i]; i++)
        dst[i] = src[i];
    dst[i] = '\0';
}

static int mq_streq(const char *a, const char *b)
{
    int i;

    for (i = 0; i < RT_MQ_NAME; i++) {
        if (a[i] != b[i])
            return 1;
        if (a[i] == '\0')
            return 0;
    }
    return 0;
}

static struct rt_mq *mq_find(const char *path)
{
    for (int i = 0; i < RT_MQ_MAX; i++)
        if (mqs[i].name[0] && !mq_streq(mqs[i].name, path))
            return &mqs[i];
    return NULL;
}

long rt_mq_open(const char *path)
{
    struct rt_proc *p = rt_cur->proc;
    u64 d = rt_spin_lock(&registry);
    int slot = mq_slot(p, 0);
    struct rt_mq *q;
    long id = -ES_EMFILE;

    if (slot < 0 || next_id == __LONG_MAX__)
        goto out;
    q = mq_find(path);
    if (!q) {
        for (int i = 0; i < RT_MQ_MAX; i++) {
            if (!mqs[i].name[0] && !mqs[i].users) {
                q = &mqs[i];
                q->count = 0;
                mq_copy_str(q->name, path);
                break;
            }
        }
    }
    if (!q) {
        id = -12;
        goto out;
    }
    q->users++;
    p->mq[slot].queue = q;
    p->mq[slot].id = id = ++next_id;
out:
    rt_spin_unlock(&registry, d);
    return id;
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

static long mq_send(struct rt_mq *q, u64 val, u32 prio)
{
    u64 deadline = 0;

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
static long mq_receive(struct rt_mq *q, void *uval, u64 ticks)
{
    u64 deadline = (ticks == RT_WAIT_FOREVER) ? 0 : rt_ticks + ticks;

    for (;;) {
        u64 d = rt_spin_lock(&q->lock);

        if (q->count && !q->reserved) {
            u64 val = q->msg[0];
            bool preempt = false;

            /* A higher-priority insertion may move the reserved item. */
            q->receiver = rt_cur;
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
            q->receiver = NULL;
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

long rt_mq_send(long mqd, u64 val, u32 prio)
{
    struct rt_mq *q = mq_get(mqd);
    long status;

    if (!q)
        return -ES_EBADF;
    status = mq_send(q, val, prio);
    mq_put(rt_cur);
    return status;
}

long rt_mq_receive_user(long mqd, void *uval, u64 ticks)
{
    struct rt_mq *q = mq_get(mqd);
    long status;

    if (!q)
        return -ES_EBADF;
    status = mq_receive(q, uval, ticks);
    mq_put(rt_cur);
    return status;
}

long rt_mq_close(long mqd)
{
    struct rt_proc *p = rt_cur->proc;
    u64 d = rt_spin_lock(&registry);
    int i = mqd > 0 ? mq_slot(p, mqd) : -1;

    if (i >= 0)
        mq_drop(p, i);
    rt_spin_unlock(&registry, d);
    return i < 0 ? -ES_EBADF : 0;
}

long rt_mq_unlink(const char *path)
{
    u64 d = rt_spin_lock(&registry);
    struct rt_mq *q = mq_find(path);

    if (q)
        q->name[0] = 0;
    rt_spin_unlock(&registry, d);
    return q ? 0 : -2;
}
