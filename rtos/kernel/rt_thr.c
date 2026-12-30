/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"

static unsigned long thread_publish_lock;
static u64 thr_tid_ctr;

/* Only a live member can publish another thread. Once the calling
 * leader is alone, the address space stays private throughout exec. */
bool rt_thr_single_leader(struct rt_proc *p)
{
    unsigned int idx;
    u64 d = rt_spin_lock(&thread_publish_lock);
    bool alone = p->state == RT_PROC_RUN && p->leader == rt_cur;

    for (rt_task_t *t = rt_ps_first(&idx); alone && t; t = rt_ps_next(&idx))
        if (t != rt_cur && rt_task_is_live(t) && t->proc == p)
            alone = false;
    rt_spin_unlock(&thread_publish_lock, d);
    return alone;
}

long sys_clone_impl(u64 *frame, u32 flags, u64 stack, u64 ptid,
                    u64 tls, u64 ctid)
{
    struct rt_proc *p = rt_cur->proc;
    rt_task_t *ct;
    u64 tid, daif, d;
    long error;
    u32 i;

    if (!p)
        return -22;
    if ((flags & RT_CLONE_NEEDS) != RT_CLONE_NEEDS ||
        (flags & ~RT_CLONE_ALLOW))
        return -22;
    if (!stack || (stack & 15u))
        return -22;
    /*
     * Finish or release the unpublished slot before this creator can be
     * descheduled by group exit. No blocking operation is needed.
     */
    daif = rt_daif_save();
    ct = rt_task_prepare_el0("thr", NULL, NULL, rt_cur->prio,
                             (void *)(unsigned long)stack);
    if (!ct) {
        rt_daif_load(daif);
        return -11;                 /* EAGAIN: task pool is full */
    }
    {
        u64 *dst = (u64 *)(void *)ct->sp;

        for (i = 0; i < 272 / 8; i++)
            dst[i] = frame[i];
        dst[2] = 0;
    }
    ct->usp = stack;
    ct->tpidr_el0 = (flags & RT_CLONE_SETTLS) ? tls : 0;
    ct->ctid = (flags & RT_CLONE_CHILD_CLEARTID) ? ctid : 0;
    ct->sig_pending = 0;
    ct->sig_val = 0;
    d = rt_spin_lock(&thread_publish_lock);
    if (p->state != RT_PROC_RUN || rt_cur->state == RT_DEAD) {
        /* ESRCH: the group has stopped accepting threads */
        error = -3;
        goto cancel;
    }
    tid = ++thr_tid_ctr + 0x100;
    if ((flags & RT_CLONE_PARENT_SETTID) && ptid) {
        /* Keep the prepared task private across the faultable store. */
        rt_spin_unlock(&thread_publish_lock, d);
        error = rt_put_user_u32((void *)ptid, (u32)tid);
        d = rt_spin_lock(&thread_publish_lock);
        if (error)
            goto cancel;
        if (p->state != RT_PROC_RUN || rt_cur->state == RT_DEAD) {
            error = -3;
            goto cancel;
        }
    }
    ct->ttbr = rt_proc_ttbr(p);
    ct->proc = p;                   /* share address space, FDs and handlers */
    ct->tid = tid;
    rt_crash_snapshot(ct, (const u64 *)ct->sp);
    rt_ready_push(ct);
    rt_spin_unlock(&thread_publish_lock, d);
    rt_daif_load(daif);
    return (long)tid;

cancel:
    rt_spin_unlock(&thread_publish_lock, d);
    rt_task_cancel_prepared(ct);
    rt_daif_load(daif);
    return error;
}

/*
 * CHILD_CLEARTID runs in the exiting thread's address space. A word
 * registered earlier can be unmapped by the time the thread exits.
 */
void rt_thr_exit(void)
{
    struct rt_proc *p = rt_cur->proc;

    u64 ctid = rt_cur->ctid;

    if (p)
        rt_robust_exit_walk(p, rt_cur);
    if (p && ctid && rt_put_user_u32((void *)ctid, 0) == 0)
        rt_futex_wake_key(p, ctid, 1);
    rt_task_exit();
    __builtin_unreachable();
}

/* Serialize the last-member decision with clone publication. A thread
 * committed to individual teardown cannot inherit leadership again. */
bool rt_thr_begin_exit(struct rt_proc *p, bool group, int *code, u32 *members)
{
    u64 d = rt_spin_lock(&thread_publish_lock);
    u64 deadline;
    u32 pending;

    if (p->state != RT_PROC_RUN)
        goto individual;
    if (!group) {
        unsigned int idx;

        if (p->leader != rt_cur)
            goto individual;
        if (!p->leader_exited) {
            p->exit_code = *code;
            p->leader_exited = 1;
        }
        for (rt_task_t *t = rt_ps_first(&idx); t; t = rt_ps_next(&idx)) {
            if (t != rt_cur && rt_task_is_live(t) && t->proc == p && !t->leaving) {
                p->leader = t;
                goto individual;
            }
        }
        *code = p->exit_code;
    }
    __atomic_store_n(&p->state, RT_PROC_EXITING, __ATOMIC_RELEASE);
    *members = rt_group_pin(p);
    rt_spin_unlock(&thread_publish_lock, d);
    deadline = rt_ticks + RT_HZ;

    for (unsigned phase = 0; phase < 2; phase++) {
        pending = *members;
        for (;;) {
            for (u32 bits = pending; bits; bits &= bits - 1) {
                u32 i = __builtin_ctz(bits);
                rt_task_t *t = rt_pool_base() + i;

                if (!phase) {
                    if (!rt_stop_member(t))
                        continue;
                    t->retirement.generation = t->incarnation;
                    t->retirement.stopped = rt_lifecycle_stamp();
                    t->retirement.drained = 0;
                    t->retirement.released = 0;
                    t->retirement.reused = 0;
                } else if (!rt_sleep_drain(t)) {
                    continue;
                }
                pending &= ~(1u << i);
            }
            if (!pending && (!phase || rt_ptimer_idle(p)))
                break;
            if ((s64)(rt_ticks - deadline) >= 0) {
                rt_puts_u64("group exit frozen phase=", phase, " ");
                rt_puts_hex("pending=", pending, "\n");
                for (;;) {
                    rt_rdy_leave(rt_cur, RT_BLOCK);
                    rt_sched();
                }
            }
            rt_sleep_ticks(1);
        }
    }
    for (u32 bits = *members; bits; bits &= bits - 1) {
        rt_task_t *t = rt_pool_base() + __builtin_ctz(bits);

        if (t->state == RT_DEAD)
            continue;
        rt_msg_abandon_task(t);
        if (t->pend_qh)
            rt_timeout_unpend(t);
        rt_mq_abandon(t);
        rt_fd_abandon_task(t);
        rt_futex_pi_owner_exit(p, t, false);
        rt_fp_drop_task(t);
        t->pend_deadline = 0;
        t->wait_mask = 0;
        rt_crash_snapshot(t, NULL);
        rt_rdy_leave(t, RT_DEAD);
    }
    return true;

individual:
    rt_cur->leaving = 1;
    rt_spin_unlock(&thread_publish_lock, d);
    return false;
}
