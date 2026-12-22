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

/* The object lock spans the condition check, linkage and state change.
 * Ready locks nest inside it. The caller schedules only after unlocking. */
void rt_wait_locked(unsigned long *lock, rt_task_t **head, rt_task_t **tail,
                    u32 source, u64 deadline)
{
    rt_task_t *t = rt_cur;

    t->wait_src = source;
    t->timed_out = 0;
    t->pend_deadline = deadline;
    t->pend_qh = head;
    t->pend_qt = tail;
    __atomic_store_n(&t->pend_owner, NULL, __ATOMIC_RELEASE);
    rt_wq_push(head, tail, t);
    __atomic_store_n(&t->pend_lock, lock, __ATOMIC_RELEASE);
    rt_rdy_leave(t, RT_BLOCK);
}

bool rt_wake_one_locked(rt_task_t **head, rt_task_t **tail)
{
    rt_task_t *w;

    do {
        w = wq_pop(head, tail);
    } while (w && w->state != RT_BLOCK);
    if (!w)
        return false;
    rt_pend_disarm(w);
    bool preempt = w->cpu == rt_cpu_id() && w->prio < rt_cur->prio;

    rt_ready_push(w);
    return preempt;
}

void rt_pend_disarm(rt_task_t *t)
{
    __atomic_store_n(&t->pend_lock, NULL, __ATOMIC_RELEASE);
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

static bool wait_unpend(rt_task_t *t, bool expired)
{
    unsigned long *lock = __atomic_load_n(&t->pend_lock, __ATOMIC_ACQUIRE);
    bool removed = false;

    if (!lock)
        return false;
    u64 d = rt_spin_lock(lock);

    if (__atomic_load_n(&t->pend_lock, __ATOMIC_RELAXED) == lock &&
        t->pend_qh && (!expired || (t->state == RT_BLOCK && t->pend_deadline &&
        (s64)(rt_ticks - t->pend_deadline) >= 0)) && unlink_waiter(t)) {
        rt_pend_disarm(t);
        removed = true;
        if (expired) {
            t->timed_out = 1;
            rt_ready_push(t);
        }
    }
    rt_spin_unlock(lock, d);
    return removed;
}

void rt_wait_timeout(rt_task_t *t)
{
    wait_unpend(t, true);
}

static void set_donor(rt_task_t *w, rt_task_t *owner)
{
    __atomic_store_n(&w->pend_owner, owner, __ATOMIC_RELEASE);
}

/* A concurrent give may have won after the tick sampled the deadline. */
static bool mutex_unpend(rt_task_t *t, bool expired)
{
    rt_mutex_t *m = __atomic_load_n(&t->pend_mutex, __ATOMIC_ACQUIRE);
    u64 d;

    bool removed = false;

    if (!m)
        return false;
    d = rt_spin_lock(&m->lock);
    if (__atomic_load_n(&t->pend_mutex, __ATOMIC_RELAXED) == m && (!expired ||
        (t->state == RT_BLOCK && t->pend_deadline &&
         (s64)(rt_ticks - t->pend_deadline) >= 0)) && unlink_waiter(t)) {
        removed = true;
        t->pend_qh = t->pend_qt = NULL;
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
    return removed;
}

void rt_mutex_timeout(rt_task_t *t)
{
    mutex_unpend(t, true);
}

static bool futex_unpend(rt_task_t *t, bool expired);

bool rt_timeout_unpend_checked(rt_task_t *t)
{
    if (t->wait_src == RT_WSRC_MUT)
        return mutex_unpend(t, false);
    if (t->wait_src == RT_WSRC_FUTX || t->wait_src == RT_WSRC_FPI)
        return futex_unpend(t, false);
    if (t->wait_src == RT_WSRC_MSG)
        return t->pend_qh && unlink_waiter(t); /* caller owns msg_lock */
    return wait_unpend(t, false);
}

void rt_timeout_unpend(rt_task_t *t)
{
    (void)rt_timeout_unpend_checked(t);
}

void rt_sem_init(rt_sem_t *s, long init)
{
    s->lock = 0;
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
        u64 d = rt_spin_lock(&s->lock);

        if (s->count > 0) {
            s->count--;
            got = 1;
        } else if (ticks != 0) {
            rt_wait_locked(&s->lock, &s->wq_head, &s->wq_tail, RT_WSRC_SEM, deadline);
        }
        rt_spin_unlock(&s->lock, d);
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
    u64 d = rt_spin_lock(&s->lock);

    s->count++;
    bool preempt = rt_wake_one_locked(&s->wq_head, &s->wq_tail);
    rt_spin_unlock(&s->lock, d);
    if (preempt)
        rt_sched();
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
        w->pend_qh = w->pend_qt = NULL;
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

/*
 * Futex wait/wake/requeue and PI futex support.
 * Lock order: futex_lock -> rdy_lk[c] (via rt_rdy_leave, rt_ready_push,
 * rt_pi_refresh, rt_higher_ready_than). Never nest with m->lock or rt_sched().
 */
#define RT_FUTEX_BUCKETS 16u
#define RT_PI_FUTEX_MAX  16u

struct rt_futex_q {
    rt_task_t *head;
    rt_task_t *tail;
};

struct rt_pi_state {
    u32 used;
    struct rt_proc *proc;
    u64 va;
    rt_task_t *owner;
    rt_task_t *wq_head;
    rt_task_t *wq_tail;
};

static unsigned long futex_lock;
static struct rt_futex_q futex_q[RT_FUTEX_BUCKETS];
static struct rt_pi_state pi_states[RT_PI_FUTEX_MAX];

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
    rt_cur->wait_src = RT_WSRC_NONE;
}

static void pi_refresh_chain(rt_task_t *t)
{
    u32 depth = 0;

    while (t && depth++ < RT_POOL_MAX) {
        if (t->state == RT_FREE || t->state == RT_DEAD)
            break;
        rt_pi_refresh(t, RT_NPRIO);
        t = __atomic_load_n(&t->pend_owner, __ATOMIC_ACQUIRE);
    }
}

static struct rt_pi_state *pi_find_locked(struct rt_proc *p, u64 va)
{
    for (u32 i = 0; i < RT_PI_FUTEX_MAX; i++)
        if (pi_states[i].used && pi_states[i].proc == p &&
            pi_states[i].va == va)
            return &pi_states[i];
    return NULL;
}

static struct rt_pi_state *pi_alloc_locked(struct rt_proc *p, u64 va)
{
    for (u32 i = 0; i < RT_PI_FUTEX_MAX; i++) {
        if (!pi_states[i].used) {
            pi_states[i].used = 1u;
            pi_states[i].proc = p;
            pi_states[i].va = va;
            pi_states[i].owner = NULL;
            pi_states[i].wq_head = NULL;
            pi_states[i].wq_tail = NULL;
            return &pi_states[i];
        }
    }
    return NULL;
}

static void pi_gc_locked(struct rt_pi_state *ps)
{
    if (ps && !ps->wq_head) {
        ps->owner = NULL;
        ps->used = 0;
    }
}

static rt_task_t *find_live_task_by_tid(struct rt_proc *p, u32 tid)
{
    rt_task_t *pool = rt_pool_base();

    if (!p || !tid)
        return NULL;
    for (u32 i = 0; i < RT_POOL_MAX; i++) {
        rt_task_t *t = &pool[i];

        if (t->state != RT_FREE && t->state != RT_DEAD &&
            t->state != RT_CREATING && t->proc == p &&
            ((u32)t->tid & RT_FUTEX_TID_MASK) == tid)
            return t;
    }
    return NULL;
}

static rt_task_t *wq_peek_highest(rt_task_t *head)
{
    rt_task_t *best = NULL;
    u32 best_prio = RT_NPRIO;

    for (rt_task_t *w = head; w; w = w->wq_next) {
        if (w->state != RT_BLOCK)
            continue;
        u32 p = __atomic_load_n(&w->prio, __ATOMIC_RELAXED);

        if (!best || p < best_prio) {
            best = w;
            best_prio = p;
        }
    }
    return best;
}

static bool wq_remove_node(rt_task_t **head, rt_task_t **tail, rt_task_t *target)
{
    rt_task_t *w = *head, *pred = NULL;

    while (w && w != target) {
        pred = w;
        w = w->wq_next;
    }
    if (!w)
        return false;
    if (pred)
        pred->wq_next = w->wq_next;
    else
        *head = w->wq_next;
    if (*tail == w)
        *tail = pred;
    w->wq_next = NULL;
    return true;
}

static bool futex_unpend(rt_task_t *t, bool expired)
{
    u64 d = rt_spin_lock(&futex_lock);
    bool unlinked = false;

    if ((t->wait_src == RT_WSRC_FUTX || t->wait_src == RT_WSRC_FPI) &&
        t->pend_qh && (!expired || (t->state == RT_BLOCK && t->pend_deadline &&
        (s64)(rt_ticks - t->pend_deadline) >= 0)) && unlink_waiter(t)) {
        t->pend_qh = NULL;
        t->pend_qt = NULL;
        t->pend_deadline = 0;
        if (t->wait_src == RT_WSRC_FPI) {
            rt_task_t *owner = __atomic_load_n(&t->pend_owner, __ATOMIC_ACQUIRE);
            struct rt_pi_state *ps = pi_find_locked(t->fut_proc, t->fut_va);

            set_donor(t, NULL);
            if (owner)
                pi_refresh_chain(owner);
            pi_gc_locked(ps);
        }
        if (expired) {
            t->timed_out = 1;
            rt_ready_push(t);
        }
        unlinked = true;
    }
    rt_spin_unlock(&futex_lock, d);
    return unlinked;
}

void rt_futex_timeout(rt_task_t *t)
{
    (void)futex_unpend(t, true);
}

static long rt_futex_wait(struct rt_proc *p, u64 va, u32 expect, u64 ticks)
{
    struct rt_futex_q *b = fx_bucket(p, va);
    const void *word = (const void *)va;
    u64 deadline = (ticks == RT_WAIT_FOREVER) ? 0 : rt_ticks + ticks;
    u32 value;

    if (rt_get_user_u32(&value, word))
        return -ES_EFAULT;
    if (value != expect)
        return -ES_EAGAIN;
    if (ticks == 0)
        return -ES_EAGAIN;
    for (;;) {
        u64 d = rt_spin_lock(&futex_lock);

        if (rt_get_user_u32(&value, word)) {
            fx_disarm();
            rt_spin_unlock(&futex_lock, d);
            return -ES_EFAULT;
        }
        /* Recheck before publishing the waiter. */
        if (value != expect) {
            fx_disarm();
            rt_spin_unlock(&futex_lock, d);
            return 0;
        }
        rt_cur->timed_out = 0;
        rt_cur->sig_intr = 0;
        rt_cur->fut_woken = 0;
        rt_cur->wait_src = RT_WSRC_FUTX;
        rt_cur->pend_deadline = deadline;
        rt_cur->pend_qh = &b->head;
        rt_cur->pend_qt = &b->tail;
        set_donor(rt_cur, NULL);
        rt_cur->fut_proc = p;
        rt_cur->fut_va = va;
        rt_wq_push(&b->head, &b->tail, rt_cur);
        rt_rdy_leave(rt_cur, RT_BLOCK);
        rt_spin_unlock(&futex_lock, d);
        rt_sched();
        if (rt_cur->timed_out) {
            fx_disarm();
            return -ES_ETIMEDOUT;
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
    u64 d = rt_spin_lock(&futex_lock);

    w = b->head;
    while (w && cnt < n) {
        rt_task_t *nx = w->wq_next;

        if (w->state == RT_BLOCK && w->wait_src == RT_WSRC_FUTX &&
            w->fut_proc == p && w->fut_va == va) {
            if (pred)
                pred->wq_next = nx;
            else
                b->head = nx;
            if (b->tail == w)
                b->tail = pred;
            w->wq_next = NULL;
            w->pend_qh = NULL;
            w->pend_qt = NULL;
            w->pend_deadline = 0;
            w->fut_woken = 1;
            rt_ready_push(w);
            cnt++;
            if (!hit || w->prio < hit->prio)
                hit = w;
        } else {
            pred = w;
        }
        w = nx;
    }
    rt_spin_unlock(&futex_lock, d);
    if (hit && hit->prio < rt_cur->prio)
        rt_sched();
    return (long)cnt;
}

static long rt_futex_requeue(struct rt_proc *p, u64 va1, u32 nr_wake,
                             u32 nr_requeue, u64 va2)
{
    struct rt_futex_q *b1 = fx_bucket(p, va1);
    struct rt_futex_q *b2 = fx_bucket(p, va2);
    rt_task_t *w, *pred = NULL, *hit = NULL;
    rt_task_t *mv_head = NULL, *mv_tail = NULL;
    u32 woken = 0, requeued = 0;
    u64 d = rt_spin_lock(&futex_lock);

    w = b1->head;
    while (w && (woken < nr_wake || requeued < nr_requeue)) {
        rt_task_t *nx = w->wq_next;

        if (w->state == RT_BLOCK && w->wait_src == RT_WSRC_FUTX &&
            w->fut_proc == p && w->fut_va == va1) {
            if (pred)
                pred->wq_next = nx;
            else
                b1->head = nx;
            if (b1->tail == w)
                b1->tail = pred;
            w->wq_next = NULL;
            if (woken < nr_wake) {
                w->pend_qh = NULL;
                w->pend_qt = NULL;
                w->pend_deadline = 0;
                w->fut_woken = 1;
                rt_ready_push(w);
                woken++;
                if (!hit || w->prio < hit->prio)
                    hit = w;
            } else {
                w->fut_va = va2;
                w->pend_qh = &b2->head;
                w->pend_qt = &b2->tail;
                rt_wq_push(&mv_head, &mv_tail, w);
                requeued++;
            }
        } else {
            pred = w;
        }
        w = nx;
    }
    if (mv_head) {
        if (!b2->head)
            b2->head = mv_head;
        else
            b2->tail->wq_next = mv_head;
        b2->tail = mv_tail;
    }
    rt_spin_unlock(&futex_lock, d);
    if (hit && hit->prio < rt_cur->prio)
        rt_sched();
    return (long)(woken + requeued);
}

static long rt_futex_lock_pi(struct rt_proc *p, u64 va, u64 ticks)
{
    u32 my_tid = (u32)rt_cur->tid & RT_FUTEX_TID_MASK;
    u64 deadline = (ticks == RT_WAIT_FOREVER) ? 0 : rt_ticks + ticks;

    if (!my_tid)
        return -ES_EINVAL;
    for (;;) {
        struct rt_pi_state *ps;
        rt_task_t *owner = NULL;
        u32 uval, owner_tid;
        u64 d = rt_spin_lock(&futex_lock);

        if (rt_get_user_u32(&uval, (const void *)va)) {
            rt_spin_unlock(&futex_lock, d);
            return -ES_EFAULT;
        }
        ps = pi_find_locked(p, va);
        owner_tid = uval & RT_FUTEX_TID_MASK;
        if ((ps && ps->owner == rt_cur) || owner_tid == my_tid) {
            rt_spin_unlock(&futex_lock, d);
            return -ES_EDEADLK;
        }
        if (owner_tid == 0 && (!ps || !ps->wq_head)) {
            u32 new_uval = my_tid | (uval & RT_FUTEX_OWNER_DIED);

            if (rt_put_user_u32((void *)va, new_uval)) {
                rt_spin_unlock(&futex_lock, d);
                return -ES_EFAULT;
            }
            pi_gc_locked(ps);
            rt_spin_unlock(&futex_lock, d);
            fx_disarm();
            return 0;
        }
        if (ps && ps->owner && ps->owner->state != RT_DEAD &&
            ps->owner->state != RT_FREE)
            owner = ps->owner;
        else
            owner = find_live_task_by_tid(p, owner_tid);
        if (!owner) {
            /* Holder died abnormally before any waiter attached. */
            u32 new_uval = my_tid | RT_FUTEX_OWNER_DIED |
                           ((ps && ps->wq_head) ? RT_FUTEX_WAITERS : 0u);

            if (rt_put_user_u32((void *)va, new_uval)) {
                rt_spin_unlock(&futex_lock, d);
                return -ES_EFAULT;
            }
            if (ps) {
                ps->owner = rt_cur;
                for (rt_task_t *w = ps->wq_head; w; w = w->wq_next)
                    set_donor(w, rt_cur);
                pi_refresh_chain(rt_cur);
                pi_gc_locked(ps);
            }
            rt_spin_unlock(&futex_lock, d);
            fx_disarm();
            return 0;
        }
        if (owner == rt_cur) {
            rt_spin_unlock(&futex_lock, d);
            return -ES_EDEADLK;
        }
        if (ticks == 0) {
            rt_spin_unlock(&futex_lock, d);
            return -ES_ETIMEDOUT;
        }
        if (!ps) {
            ps = pi_alloc_locked(p, va);
            if (!ps) {
                rt_spin_unlock(&futex_lock, d);
                return -ES_ENOMEM;
            }
        }
        if (!(uval & RT_FUTEX_WAITERS)) {
            if (rt_put_user_u32((void *)va, uval | RT_FUTEX_WAITERS)) {
                pi_gc_locked(ps);
                rt_spin_unlock(&futex_lock, d);
                return -ES_EFAULT;
            }
        }
        ps->owner = owner;
        rt_cur->timed_out = 0;
        rt_cur->sig_intr = 0;
        rt_cur->fut_woken = 0;
        rt_cur->wait_src = RT_WSRC_FPI;
        rt_cur->pend_deadline = deadline;
        rt_cur->pend_qh = &ps->wq_head;
        rt_cur->pend_qt = &ps->wq_tail;
        rt_cur->fut_proc = p;
        rt_cur->fut_va = va;
        set_donor(rt_cur, owner);
        rt_wq_push(&ps->wq_head, &ps->wq_tail, rt_cur);
        rt_rdy_leave(rt_cur, RT_BLOCK);
        pi_refresh_chain(owner);
        rt_spin_unlock(&futex_lock, d);
        rt_sched();
        if (rt_cur->fut_woken) {
            fx_disarm();
            return 0;
        }
        if (rt_cur->timed_out) {
            fx_disarm();
            return -ES_ETIMEDOUT;
        }
        if (rt_cur->sig_intr) {
            fx_disarm();
            return ES_ERESTARTSYS;
        }
    }
}

static long rt_futex_unlock_pi(struct rt_proc *p, u64 va)
{
    u32 my_tid = (u32)rt_cur->tid & RT_FUTEX_TID_MASK;
    struct rt_pi_state *ps;
    rt_task_t *next = NULL;
    bool resched = false;
    u32 uval, new_uval;
    u64 d;

    if (!my_tid)
        return -ES_EINVAL;
    d = rt_spin_lock(&futex_lock);
    if (rt_get_user_u32(&uval, (const void *)va)) {
        rt_spin_unlock(&futex_lock, d);
        return -ES_EFAULT;
    }
    ps = pi_find_locked(p, va);
    if (ps && ps->owner) {
        if (ps->owner != rt_cur) {
            rt_spin_unlock(&futex_lock, d);
            return -ES_EPERM;
        }
    } else if ((uval & RT_FUTEX_TID_MASK) != my_tid) {
        rt_spin_unlock(&futex_lock, d);
        return -ES_EPERM;
    }
    if (ps)
        next = wq_peek_highest(ps->wq_head);
    if (next) {
        bool has_more = (ps->wq_head != next) || (next->wq_next != NULL);

        new_uval = ((u32)next->tid & RT_FUTEX_TID_MASK) |
                   (has_more ? RT_FUTEX_WAITERS : 0u);
    } else {
        new_uval = 0u;
    }
    if (rt_put_user_u32((void *)va, new_uval)) {
        rt_spin_unlock(&futex_lock, d);
        return -ES_EFAULT;
    }
    if (ps) {
        if (next)
            wq_remove_node(&ps->wq_head, &ps->wq_tail, next);
        ps->owner = next;
        for (rt_task_t *w = ps->wq_head; w; w = w->wq_next)
            set_donor(w, next);
        if (next)
            set_donor(next, NULL);
        pi_gc_locked(ps);
    }
    pi_refresh_chain(rt_cur);
    if (next) {
        next->pend_deadline = 0;
        next->pend_qh = NULL;
        next->pend_qt = NULL;
        next->fut_woken = 1;
        pi_refresh_chain(next);
        if (next->cpu == rt_cpu_id() &&
            __atomic_load_n(&next->prio, __ATOMIC_RELAXED) <
            __atomic_load_n(&rt_cur->prio, __ATOMIC_RELAXED))
            resched = true;
        rt_ready_push(next);
    }
    if (!resched && rt_higher_ready_than(rt_cur))
        resched = true;
    rt_spin_unlock(&futex_lock, d);
    if (resched)
        rt_sched();
    return 0;
}

static void pi_handoff_dead_locked(struct rt_pi_state *ps, bool in_addr_space)
{
    rt_task_t *next = wq_peek_highest(ps->wq_head);

    if (next)
        wq_remove_node(&ps->wq_head, &ps->wq_tail, next);
    if (in_addr_space) {
        u32 new_uval = next
            ? (((u32)next->tid & RT_FUTEX_TID_MASK) | RT_FUTEX_OWNER_DIED |
               (ps->wq_head ? RT_FUTEX_WAITERS : 0u))
            : RT_FUTEX_OWNER_DIED;

        (void)rt_put_user_u32((void *)ps->va, new_uval);
    }
    ps->owner = next;
    for (rt_task_t *w = ps->wq_head; w; w = w->wq_next)
        set_donor(w, next);
    if (next) {
        set_donor(next, NULL);
        next->pend_deadline = 0;
        next->pend_qh = NULL;
        next->pend_qt = NULL;
        next->fut_woken = 1;
        pi_refresh_chain(next);
        rt_ready_push(next);
    }
    pi_gc_locked(ps);
}

void rt_futex_pi_owner_exit(struct rt_proc *p, rt_task_t *dying,
                            bool in_addr_space)
{
    u64 d;

    if (!p || !dying)
        return;
    d = rt_spin_lock(&futex_lock);
    for (u32 i = 0; i < RT_PI_FUTEX_MAX; i++) {
        if (pi_states[i].used && pi_states[i].proc == p &&
            pi_states[i].owner == dying)
            pi_handoff_dead_locked(&pi_states[i], in_addr_space);
    }
    pi_refresh_chain(dying);
    rt_spin_unlock(&futex_lock, d);
}

void rt_futex_pi_robust_handle(struct rt_proc *p, rt_task_t *dying, u64 va)
{
    u32 my_tid, uval;
    u64 d;

    if (!p || !dying || (va & (sizeof(u32) - 1)))
        return;
    my_tid = (u32)dying->tid & RT_FUTEX_TID_MASK;
    if (!my_tid)
        return;
    d = rt_spin_lock(&futex_lock);
    if (rt_get_user_u32(&uval, (const void *)va) == 0 &&
        (uval & RT_FUTEX_TID_MASK) == my_tid) {
        struct rt_pi_state *ps = pi_find_locked(p, va);

        if (ps) {
            pi_handoff_dead_locked(ps, true);
        } else {
            (void)rt_put_user_u32((void *)va,
                (uval & ~RT_FUTEX_TID_MASK) | RT_FUTEX_OWNER_DIED);
        }
    }
    rt_spin_unlock(&futex_lock, d);
}

long rt_futex(struct rt_proc *p, u64 uaddr, u32 op, u32 val,
              u64 ticks, u64 uaddr2)
{
    if (!p)
        return -ES_EINVAL;
    switch (op) {
    case RT_FUTEX_WAIT:
        return rt_futex_wait(p, uaddr, val, ticks);
    case RT_FUTEX_WAKE:
        return rt_futex_wake_key(p, uaddr, val);
    case RT_FUTEX_REQUEUE:
        return rt_futex_requeue(p, uaddr, val, (u32)ticks, uaddr2);
    case RT_FUTEX_LOCK_PI:
        return rt_futex_lock_pi(p, uaddr, ticks);
    case RT_FUTEX_UNLOCK_PI:
        return rt_futex_unlock_pi(p, uaddr);
    default:
        return -ES_ENOSYS;
    }
}
