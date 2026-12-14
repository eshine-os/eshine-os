/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"

/* 站三十五:线程——多执行体纵队的第一柱。musl 1.2.5 aarch64
 * 实测契约(clone.s/pthread_create.c/pthread_join.c):
 *
 *   __clone(func,stack,flags,arg,ptid,tls,ctid)
 *     -> SYS_clone(220, flags, stack, ptid, tls, ctid)
 *   子:帧整拷+**x0=0**+SP=传入栈(musl 父已把 func/arg 压其上),
 *       回到 svc 后继指令,func 返回即 SYS_exit(93);
 *   join=纯用户态 futex(等 pthread 结构 detach_state),内核只须
 *       兑现 CHILD_CLEARTID:线程退出时 *ctid=0+futex 唤醒
 *       (musl 传 &__thread_list_lock,持锁死线程的释放面,Linux
 *       同语义);
 *   PARENT_SETTID:父语境写 tid 到 *ptid(在 rt_syscall 包装层,
 *       access_ok 纪律同站 28);
 *   SETTLS:新任务 tpidr 初值(vec.S 簿记每切换存还 TPIDR_EL0;
 *       musl 主线程自写——aarch64 set_thread_area=用户态 msr)。
 *
 * 线程=同 proc 的 EL0 任务:共享地址空间(同 ttbr)/fd 表(同
 * rt_proc.fds,无 DUP)/信号 handler 面(fork 组拷已就绪);
 * 退场语义二分:非 leader=纯任务死(proc 不动,wait4 只认
 * leader);leader(或 exit_group)退场=清扫线程群再走既有进程
 * 退场链(孤儿 futex 持有者不悬空——组清扫摘 pend 队+摘 rdy)。
 *
 * v0 边界(spec §4):pending 仍 proc 级位图;futex PI/robust 不做
 * (musl 默认 mutex 纯 WAIT/WAKE);线程全核 0 亲和(无跨核迁移);
 * 非 CLONE_THREAD 的 clone 族拒;tid=发号器(0=非法,leader=pid)。 */

static unsigned long thread_publish_lock;
static u64 thr_tid_ctr;         /* 发号器(0x100 起,免与 pid 混) */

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
        return -22;                 /* v0:只认线程族旗集 */
    if (!stack || (stack & 15u))
        return -22;                 /* AAPCS64:SP 16 对齐 */
    /* Finish or release the unpublished slot before this creator can
     * be descheduled by group exit. No blocking operation is needed. */
    daif = rt_daif_save();
    ct = rt_task_prepare_el0("thr", NULL, NULL, rt_cur->prio,
                             (void *)(unsigned long)stack);
    if (!ct) {
        rt_daif_load(daif);
        return -11;                 /* EAGAIN: task pool is full */
    }
    {   /* 帧整拷(fork 同款)+x0=0:子回 svc 后继指令零号返 */
        u64 *dst = (u64 *)(void *)ct->sp;

        for (i = 0; i < 272 / 8; i++)
            dst[i] = frame[i];
        dst[2] = 0;                 /* x0 槽@16 */
    }
    ct->usp = stack;                /* musl 父压的 func/arg 在栈顶 */
    ct->tpidr_el0 = (flags & RT_CLONE_SETTLS) ? tls : 0;
    ct->ctid = (flags & RT_CLONE_CHILD_CLEARTID) ? ctid : 0;
    ct->sig_pending = 0;             /* 站38:任务级信号面,新槽必清 */
    ct->sig_val = 0;
    d = rt_spin_lock(&thread_publish_lock);
    if (p->state != RT_PROC_RUN || rt_cur->state == RT_DEAD) {
        error = -3;             /* ESRCH: the group has stopped accepting threads */
        goto cancel;
    }
    tid = ++thr_tid_ctr + 0x100;
    if ((flags & RT_CLONE_PARENT_SETTID) && ptid &&
        rt_put_user_u32((void *)ptid, (u32)tid)) {
        error = -14;
        goto cancel;
    }
    ct->ttbr = rt_proc_ttbr(p);
    ct->proc = p;                   /* share address space, FDs and handlers */
    ct->tid = tid;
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

/* CHILD_CLEARTID runs in the exiting thread's address space. A word
 * registered earlier can be unmapped by the time the thread exits. */
void rt_thr_exit(void)
{
    struct rt_proc *p = rt_cur->proc;

    u64 ctid = rt_cur->ctid;

    if (p)
        rt_robust_exit_walk(p, rt_cur);
    if (p && ctid && rt_put_user_u32((void *)ctid, 0) == 0)
        rt_futex_wake_key(p, ctid, 1);
    rt_task_exit();                 /* noreturn:DEAD+切走 */
    __builtin_unreachable();
}

/* Close thread publication before scanning the group. Unpublished
 * slots remain owned by their creators, including a failed clone. */
void rt_thr_group_kill(struct rt_proc *p)
{
    unsigned int idx;
    u64 d;
    rt_task_t *t;

    if (!p)
        return;
    d = rt_spin_lock(&thread_publish_lock);
    p->state = RT_PROC_EXITING;
    rt_spin_unlock(&thread_publish_lock, d);

    d = rt_daif_save();
    for (t = rt_ps_first(&idx); t; t = rt_ps_next(&idx)) {
        if (t->state == RT_FREE || t->state == RT_DEAD ||
            t->state == RT_CREATING || t == p->leader || t->proc != p)
            continue;
        rt_rdy_leave(t, RT_BLOCK);
        rt_msg_abandon_task(t);
        rt_fd_abandon_task(t);
        if (t->pend_qh)
            rt_timeout_unpend(t);  /* futex/sem 等待队自摘 */
        t->pend_deadline = 0;
        t->wait_mask = 0;
        rt_rdy_leave(t, RT_DEAD);
    }
    rt_daif_load(d);
}
