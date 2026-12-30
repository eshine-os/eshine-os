/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "sys_internal.h"
#include "miniuart.h"
#include "hvc.h"
#include "kernel/include/version.h"

/* Serialize wait registration with zombie publication and reaping. */
static unsigned long proc_wait_lock;
/* PIDs are one-based slot numbers and may be recycled during copyout. */
static u64 reap_generation[RT_PROC_MAX];

long sys_getpid(u64 *frame)
{
    (void)frame;
    return (long)rt_pid_of(rt_cur);
}

long sys_sysinfo(u64 *frame)
{
    struct rt_sysinfo *ub = (struct rt_sysinfo *)FR(0);
    u64 len = FR(1);
    struct rt_sysinfo si;
    u32 i;

    if (len < sizeof(si))
        return -ES_EINVAL;
    if (!sys_access_ok(ub, sizeof(si)))
        return -ES_EFAULT;
    for (i = 0; i + 1 < sizeof(si.ver) && ESHINE_VERSION_STR[i]; i++)
        si.ver[i] = ESHINE_VERSION_STR[i];
    for (; i < sizeof(si.ver); i++)
        si.ver[i] = '\0';
    si.tick = rt_ticks;
    si.el0 = 1;
    si.rsv = 0;
    return rt_copy_to_user(ub, &si, sizeof(si));
}

/*
 * Fetch the next link before waking a waiter. The walk is best effort because
 * the registered list is in the exiting process's address space.
 */
void rt_robust_exit_walk(struct rt_proc *p, rt_task_t *t)
{
    u64 node;
    u32 guard = 0;

    if (!p || !t)
        return;
    rt_futex_pi_owner_exit(p, t, true);
    node = t->robust_head;
    t->robust_head = 0;
    t->robust_len = 0;
    while (node && guard++ < 100) {
        u64 next;

        if ((node & (sizeof(next) - 1)) ||
            !sys_access_ok((const void *)node, sizeof(next)) ||
            rt_load_user_u64(&next, (const void *)node))
            break;
        rt_futex_pi_robust_handle(p, t, node);
        rt_futex_wake_key(p, node, 1);
        node = next;
    }
}

static long do_exit(u64 *frame, bool group)
{
    int code = (int)FR(0);
    struct rt_proc *p = rt_cur->proc;
    u32 members = 0;
    bool coordinator = p && rt_thr_begin_exit(p, group, &code, &members);


    rt_msg_abandon_task(rt_cur);
    rt_fd_abandon_task(rt_cur);
    if (p) {
        u64 d;

        if (!coordinator) {
            rt_thr_exit();
            __builtin_unreachable();
        }
        if (p->console_root)
            rt_console_revoke(p);
        rt_robust_exit_walk(p, rt_cur);
        rt_fp_drop_task(rt_cur);
        sys_ptimer_exit_all(p);
        rt_mq_exit(p);
        rt_msg_exit(p);
        rt_fd_close_all(p);
        rt_proc_exit(p, code);
        rt_group_release(members);
        rt_cur->proc = NULL;

        d = rt_spin_lock(&proc_wait_lock);

        __atomic_store_n(&p->state, RT_PROC_ZOMBIE, __ATOMIC_RELEASE);
        rt_task_wake_all(RT_PROC_BIT);
        rt_spin_unlock(&proc_wait_lock, d);
    }
    rt_task_exit();
    __builtin_unreachable();
}

long sys_exit(u64 *frame)
{
    return do_exit(frame, false);
}

long sys_exit_group(u64 *frame)
{
    return do_exit(frame, true);
}

void rt_admin_wake(void)
{
    u64 d = rt_spin_lock(&proc_wait_lock);

    rt_task_wake_all(RT_PROC_BIT);
    rt_spin_unlock(&proc_wait_lock, d);
}

long sys_wait4(u64 *frame)
{
    struct rt_proc *parent = rt_cur->proc;
    long pid = (long)FR(0);
    void *ust = (void *)FR(1);
    bool nohang = FR(2) & 1u;

    if (!parent || (pid != -1 && (pid <= 0 || pid > RT_PROC_MAX)))
        return -ES_EINVAL;
    for (;;) {
        u64 d = rt_spin_lock(&proc_wait_lock);
        struct rt_proc *z;

        if (pid == -1 && parent->console_shell && rt_admin_pending()) {
            rt_spin_unlock(&proc_wait_lock, d);
            return -ES_EINTR;
        }
        z = rt_proc_zombie_find(parent, (int)pid);

        if (z) {
            int child = z->pid;
            u32 slot = (u32)child - 1;
            u64 status = (u32)z->exit_code;
            u32 bytes = sizeof(status);

            /* Native fork returns a raw word. The clone/waitpid ABI uses
             * an int even if the destination is the last word of a page. */
            if (z->clone_child || pid == -1) {
                status = (status & 255u) << 8;
                bytes = sizeof(u32);
                if (pid == -1 && parent->console_shell && z->console_root)
                    status |= z->console_status;
            }

            if (ust) {
                u64 generation = reap_generation[slot];

                rt_spin_unlock(&proc_wait_lock, d);
                if (sys_copy_to_user_checked(ust, &status, bytes))
                    return -ES_EFAULT;
                d = rt_spin_lock(&proc_wait_lock);
                if (generation != reap_generation[slot]) {
                    rt_spin_unlock(&proc_wait_lock, d);
                    return -10; /* Another waiter reaped this child. */
                }
            }
            reap_generation[slot]++;
            rt_proc_reap(z);
            rt_spin_unlock(&proc_wait_lock, d);
            return child;
        }
        if (rt_proc_child_alive(parent, (int)pid) <= 0) {
            rt_spin_unlock(&proc_wait_lock, d);
            return -10;
        }
        if (nohang) {
            rt_spin_unlock(&proc_wait_lock, d);
            return 0;
        }
        /* An exact blocking wait lasts until exit. Never nominate a
         * background child from wait-any or a nonblocking reap. */
        if (pid > 0 && parent->leader == rt_cur &&
            (parent->console_shell ||
             __atomic_load_n(&parent->console_waited, __ATOMIC_ACQUIRE))) {
            struct rt_proc *child = rt_proc_lookup((int)pid);

            if (child && child->parent == parent->pid)
                __atomic_store_n(&child->console_waited, true, __ATOMIC_RELEASE);
        }
        rt_cur->wait_mask = RT_PROC_BIT;
        rt_rdy_leave(rt_cur, RT_BLOCK);
        rt_spin_unlock(&proc_wait_lock, d);
        rt_sched();
    }
}

long sys_fork(u64 *frame)
{
    struct rt_proc *pp = rt_cur->proc, *cp;
    rt_task_t *ct;
    bool console = FR(8) == ES_NR_console_fork;

    if (!pp)
        return -ES_EINVAL;
    if (console && (!pp->console_shell || pp->leader != rt_cur))
        return -ES_EPERM;
    if (!(pp->caps & CAP_SPAWN))
        return -1;
    if (rt_proc_create(pp, NULL, &cp) < 0)
        return -ES_EAGAIN;
    if (rt_proc_fork_as(pp, cp) < 0) {
        rt_proc_exit(cp, 0);
        rt_proc_reap(cp);
        return -ES_ENOMEM;
    }
    /* Bind before the child can run. Ordinary fork inherits the session
     * generation only, never its parent's foreground or manager rights. */
    cp->console_epoch = pp->console_epoch;
    if (console && !rt_console_bind(cp)) {
        rt_proc_exit(cp, 0);
        rt_proc_reap(cp);
        return -ES_EAGAIN;
    }
    ct = rt_task_prepare_el0("child", NULL, NULL, rt_cur->prio + 1,
                             (void *)rt_cur->usp);
    if (!ct) {
        if (console)
            rt_console_revoke(cp);
        rt_proc_exit(cp, 0);
        rt_proc_reap(cp);
        return -ES_EAGAIN;
    }
    cp->clone_child = FR(8) == ES_NR_clone;
    rt_msg_fork(pp, cp);
    rt_mq_fork(pp, cp);
    rt_fd_fork(pp, cp);
    rt_sig_fork(pp, cp);
    {
        u64 *dst = (u64 *)(void *)ct->sp;
        u32 i;

        for (i = 0; i < 272 / 8; i++)
            dst[i] = frame[i];
        /* Only the native fork ABI uses a child sentinel. */
        dst[2] = cp->clone_child ? 0 : RT_FORK_MAGIC;
    }
    rt_fp_fork_copy(ct, rt_cur);
    ct->usp = rt_cur->usp;
    /* EL0 may have installed TLS since the last scheduler save. */
    __asm__ volatile("mrs %0, tpidr_el0" : "=r"(ct->tpidr_el0));
    ct->proc = cp;
    ct->ttbr = rt_proc_ttbr(cp);
    ct->tid = (u64)cp->pid;
    cp->leader = ct;
    rt_crash_snapshot(ct, (const u64 *)ct->sp);
    rt_proc_publish(cp);
    rt_ready_push(ct);
    return (long)cp->pid;
}

long sys_exec_setup(u64 *frame)
{
    rt_proc_t *p = rt_cur->proc;

    if (!p)
        return -ES_EPERM;
    if (!rt_as_exec_valid(p, FR(0), FR(1)))
        return -ES_EINVAL;
    /* Keep the current (possibly reduced) mask across frame replacement. */
    rt_fd_close_exec(p);
    p->loaded_program = true;
    p->brk = p->mmap_next;
    rt_cur->robust_head = 0;
    rt_cur->robust_len = 0;
    return sys_exec_setup_impl(frame, FR(0), FR(1), FR(2), 0, 0, 0);
}

long sys_kill(u64 *frame)
{
    if (rt_cur->proc && !(rt_cur->proc->caps & CAP_KILL))
        return -1;
    return rt_sig_kill((int)FR(0), (u32)FR(1));
}

long sys_sigaction(u64 *frame)
{
    if (!rt_cur->proc)
        return -ES_EINVAL;
    /* FR(3) carries flags; legacy 2/3-arg callers pass zero or sigsetsize,
     * which masks to no supported bits and keeps the classic face. */
    return rt_sig_action(rt_cur->proc, (u32)FR(0), FR(1), FR(2), (u32)FR(3));
}

long sys_sigqueueinfo(u64 *frame)
{
    if (rt_cur->proc && !(rt_cur->proc->caps & CAP_KILL))
        return -1;
    return rt_sig_queueinfo((long)FR(0), (u32)FR(1), FR(2));
}

long sys_sigtimedwait(u64 *frame)
{
    if (!rt_cur->proc)
        return -ES_EINVAL;
    return rt_sig_timedwait((u32)FR(0), FR(1));
}

long sys_rt_sigreturn(u64 *frame)
{
    int fault = 0;
    long r = rt_sig_return(frame, &fault);

    if (fault) {
        /* Forged or unreadable ucontext: terminate with a fault record. */
        sys_mark_console_fault();
        rt_crash_record(rt_cur->proc, frame, 0, frame[0], 0, 139u);
        frame[2] = 139;
        sys_exit_group(frame);
        __builtin_unreachable();
    }
    return r;
}

long sys_set_tid_address(u64 *frame)
{
    rt_cur->ctid = FR(0);
    return (long)rt_cur->tid;
}

long sys_rt_sigprocmask(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    u32 how = (u32)FR(0);
    const void *uset = (const void *)FR(1);
    void *uold = (void *)FR(2);
    u64 set, old;                 /* 8-byte user ABI, 32-bit signal mask */

    if (!p || (uset && how > 2))
        return -ES_EINVAL;
    if (uset && sys_copy_from_user_checked(&set, uset, sizeof(set)))
        return -ES_EFAULT;
    old = p->sig_blocked;
    if (uold && sys_copy_to_user_checked(uold, &old, sizeof(old)))
        return -ES_EFAULT;
    if (uset) {
        set &= ~RT_SIG_FIXED;
        if (how == 0)
            p->sig_blocked |= (u32)set;
        else if (how == 1)
            p->sig_blocked &= ~(u32)set;
        else
            p->sig_blocked = (u32)set;
    }
    return 0;
}

long sys_clone(u64 *frame)
{
    u32 flags = (u32)FR(0);
    u64 stack = FR(1), ptid = FR(2), tls = FR(3), ctid = FR(4);

    if (!rt_cur->proc)
        return -ES_EINVAL;
    if (!(rt_cur->proc->caps & CAP_SPAWN))
        return -1;
    if ((flags & RT_CLONE_PARENT_SETTID) && ptid &&
        !sys_access_ok((void *)ptid, sizeof(u32)))
        return -ES_EFAULT;
    if ((flags & RT_CLONE_CHILD_CLEARTID) && ctid &&
        !sys_access_ok((void *)ctid, sizeof(u32)))
        return -ES_EFAULT;
    if ((flags & RT_CLONE_SETTLS) && tls &&
        tls < 0x40200000UL)
        return -ES_EINVAL;
    /* AArch64 musl implements fork with clone(SIGCHLD, 0). */
    if (!(flags & RT_CLONE_THREAD) &&
        !(flags & ~(RT_CLONE_VM | RT_CLONE_VFORK | 0xFFu)))
        return sys_fork(frame);
    return sys_clone_impl(frame, flags, stack, ptid, tls, ctid);
}

long sys_gettid(u64 *frame)
{
    (void)frame;
    return (long)rt_cur->tid;
}

long sys_cap_drop(u64 *frame)
{
    static unsigned long drop_lock;
    rt_proc_t *p = rt_cur->proc;
    u64 d;

    if (!p)
        return -ES_EINVAL;
    d = rt_spin_lock(&drop_lock);
    __atomic_store_n(&p->caps, p->caps & ~FR(0), __ATOMIC_RELEASE);
    rt_spin_unlock(&drop_lock, d);
    return 0;
}

long sys_cap_get(u64 *frame)
{
    (void)frame;
    if (!rt_cur->proc)
        return -ES_EINVAL;
    return (long)__atomic_load_n(&rt_cur->proc->caps, __ATOMIC_ACQUIRE);
}

long sys_uuid_get(u64 *frame)
{
    (void)frame;
    if (!rt_cur->proc)
        return -ES_EINVAL;
    return (long)rt_cur->proc->uuid;
}

long sys_rlimit_self(u64 *frame)
{
    u32 fd = (u32)FR(0), ch = (u32)FR(1);

    if (!rt_cur->proc)
        return -ES_EINVAL;
    rt_fd_lower_limit(rt_cur->proc, fd);
    if (ch)
        rt_proc_lower_child_limit(rt_cur->proc, ch);
    return 0;
}

long sys_getrandom(u64 *frame)
{
    void *ub = (void *)FR(0);
    u32 len = (u32)FR(1);
    char kb[512];

    if (len > sizeof(kb))
        return -ES_EINVAL;
    if (len && !sys_access_ok(ub, len))
        return -ES_EFAULT;
    rt_rng_fill(kb, len);
    return rt_copy_to_user(ub, kb, len) ? -ES_EFAULT : (long)len;
}

long sys_uid0(u64 *frame)
{
    (void)frame;
    return 0;
}

long sys_hvc(u64 *frame)
{
    long fn = (long)FR(0);

    if (fn != 1 && (!rt_cur->proc || !(rt_cur->proc->caps & CAP_XVM_ADMIN)))
        return -ES_EPERM;
    switch (fn) {
    case 1:
        hvc_yield();
        return 0;
    case 2:
        hvc_host();
        return 0;
    case 3:
        hvc_exit();
        __builtin_unreachable();
    default:
        return -ES_EINVAL;
    }
}

static rt_task_t *sched_target(long pid, struct rt_proc **pp)
{
    struct rt_proc *p = rt_cur->proc;

    if (!p)
        return NULL;
    if (pid <= 0) {
        if (pp)
            *pp = p;
        return rt_cur;
    }
    p = (u64)pid <= RT_PROC_MAX ? rt_proc_lookup((int)pid) : NULL;
    if (p) {
        if (pp)
            *pp = p;
        return p->leader;
    }
    {
        unsigned int idx;
        rt_task_t *cand;

        for (cand = rt_ps_first(&idx); cand; cand = rt_ps_next(&idx)) {
            if (rt_task_is_live(cand) && cand->proc &&
                cand->tid == (u64)pid) {
                if (pp)
                    *pp = cand->proc;
                return cand;
            }
        }
    }
    return NULL;
}

static void sched_apply_prio(rt_task_t *t, u32 np)
{
    rt_pi_refresh(t, np);
}

long sys_sched_getparam(u64 *frame)
{
    rt_task_t *t = sched_target((long)FR(0), NULL);
    u32 prio;

    if (!t)
        return -ES_EINVAL;
    prio = t->base_prio;
    return sys_copy_to_user_checked((void *)FR(1), &prio, sizeof(prio));
}

long sys_sched_setparam(u64 *frame)
{
    rt_task_t *t = sched_target((long)FR(0), NULL);
    u32 prio;

    if (!t)
        return -ES_EINVAL;
    if (sys_copy_from_user_checked(&prio, (const void *)FR(1), sizeof(prio)))
        return -ES_EFAULT;
    if (prio >= 32u)
        return -ES_EINVAL;
    sched_apply_prio(t, prio);
    return 0;
}

long sys_sched_setscheduler(u64 *frame)
{
    rt_task_t *t = sched_target((long)FR(0), NULL);
    u32 prio;

    /* The scheduler still uses the same priority queue for either policy. */
    if (!t || (long)FR(1) > SCHED_FIFO)
        return -ES_EINVAL;
    if (sys_copy_from_user_checked(&prio, (const void *)FR(2), sizeof(prio)))
        return -ES_EFAULT;
    if (prio >= 32u)
        return -ES_EINVAL;
    sched_apply_prio(t, prio);
    return 0;
}

long sys_sched_getscheduler(u64 *frame)
{
    if (!sched_target((long)FR(0), NULL))
        return -ES_ESRCH;
    return SCHED_FIFO;
}

long sys_sched_yield(u64 *frame)
{
    (void)frame;
    rt_sched();
    return 0;
}

long sys_sched_get_priority_max(u64 *frame)
{
    (void)frame;
    return 31;
}

long sys_sched_get_priority_min(u64 *frame)
{
    (void)frame;
    return 0;
}

long sys_sched_rr_get_interval(u64 *frame)
{
    const u64 ts[2] = { 0, (u64)RT_SLICE * 10 * 1000 * 1000 };
    void *uts = (void *)FR(1);

    if (!sys_access_ok(uts, sizeof(ts)))
        return -ES_EFAULT;
    if (!sched_target((long)FR(0), NULL))
        return -ES_ESRCH;
    return rt_copy_to_user(uts, ts, sizeof(ts));
}

long sys_sched_setaffinity(u64 *frame)
{
    rt_task_t *t = sched_target((long)FR(0), NULL);
    u32 mask;

    if (!t)
        return -ES_EINVAL;
    if (sys_copy_from_user_checked(&mask, (const void *)FR(2), sizeof(mask)))
        return -ES_EFAULT;
    mask &= 3u;
    if (!mask)
        return -ES_EINVAL;
    __atomic_store_n(&t->target_cpu, (mask & 1u) ? 0 : 1, __ATOMIC_RELEASE);
    rt_ipi(__atomic_load_n(&t->cpu, __ATOMIC_ACQUIRE));
    return 0;
}

long sys_sched_getaffinity(u64 *frame)
{
    rt_task_t *t = sched_target((long)FR(0), NULL);
    u32 mask;

    if (!t)
        return -ES_ESRCH;
    mask = 1u << __atomic_load_n(&t->target_cpu, __ATOMIC_ACQUIRE);
    return sys_copy_to_user_checked((void *)FR(2), &mask, sizeof(mask))
           ? -ES_EFAULT : (long)sizeof(mask);
}

long sys_getcpu(u64 *frame)
{
    void *ucpu = (void *)FR(0), *unode = (void *)FR(1);
    u32 cpu = rt_cpu_id(), node = 0;

    if ((ucpu && !sys_access_ok(ucpu, sizeof(cpu))) ||
        (unode && !sys_access_ok(unode, sizeof(node))))
        return -ES_EFAULT;
    if ((ucpu && rt_copy_to_user(ucpu, &cpu, sizeof(cpu))) ||
        (unode && rt_copy_to_user(unode, &node, sizeof(node))))
        return -ES_EFAULT;
    return 0;
}

long sys_setpriority(u64 *frame)
{
    int n = (int)FR(2);
    rt_task_t *t;

    if ((int)FR(0) != 0 || n < -20 || n > 19)
        return -ES_EINVAL;
    t = sched_target((u32)FR(1), NULL);
    if (!t)
        return -ES_ESRCH;
    rt_set_nice(t, n);
    return 0;
}

long sys_getpriority(u64 *frame)
{
    rt_task_t *t;

    if ((int)FR(0) != 0)
        return -ES_EINVAL;
    t = sched_target((u32)FR(1), NULL);
    if (!t)
        return -ES_ESRCH;
    /* The raw syscall must keep valid negative nice values out of errno. */
    return 20 - __atomic_load_n(&t->nice, __ATOMIC_RELAXED);
}

long sys_rt_sigpending(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    u64 set = p ? ((u64)p->sig_pending | rt_cur->sig_pending) : 0;

    return sys_copy_to_user_checked((void *)FR(0), &set, sizeof(set));
}

long sys_rt_sigsuspend(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    u32 old;
    u64 mask;

    if (!p)
        return -ES_EINVAL;
    if (sys_copy_from_user_checked(&mask, (const void *)FR(0), sizeof(mask)))
        return -ES_EFAULT;
    old = p->sig_blocked;
    p->sig_blocked = (u32)mask & ~RT_SIG_FIXED;
    /* Publish the blocked state before allowing signal delivery. */
    for (;;) {
        u64 d;

        if ((p->sig_pending | rt_cur->sig_pending) & ~p->sig_blocked)
            break;
        d = rt_daif_save();
        if ((p->sig_pending | rt_cur->sig_pending) & ~p->sig_blocked) {
            rt_daif_load(d);
            break;
        }
        rt_cur->wait_mask = RT_SIG_BIT;
        rt_rdy_leave(rt_cur, RT_BLOCK);
        rt_daif_load(d);
        rt_sched();
        rt_cur->wait_mask = 0;
    }
    p->sig_retmask = old;
    p->sig_suspflag = 1;
    return -4;
}

long sys_sigaltstack(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    const void *unew = (const void *)FR(0);
    void *uold = (void *)FR(1);
    u64 new[2], old[2];           /* Existing registration ABI: SP, size. */

    if (!p)
        return -ES_EINVAL;
    if (unew && sys_copy_from_user_checked(new, unew, sizeof(new)))
        return -ES_EFAULT;
    old[0] = p->sig_altsp;
    old[1] = p->sig_altsize;
    if (uold && sys_copy_to_user_checked(uold, old, sizeof(old)))
        return -ES_EFAULT;
    if (unew) {
        p->sig_altsp = new[0];
        p->sig_altsize = (u32)new[1];
    }
    return 0;
}

long sys_setsid(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;

    (void)frame;
    if (!p)
        return -ES_EPERM;
    p->sid = p->pid;
    p->pgid = p->pid;
    return (long)p->pid;
}

long sys_getsid(u64 *frame)
{
    struct rt_proc *p = (long)FR(0) <= 0 ? rt_cur->proc
                                         : rt_proc_lookup((int)FR(0));

    return p ? (long)p->sid : -ES_ESRCH;
}

long sys_setpgid(u64 *frame)
{
    struct rt_proc *p = (long)FR(0) <= 0 ? rt_cur->proc
                                         : rt_proc_lookup((int)FR(0));
    struct rt_proc *g;

    if (!p)
        return -ES_ESRCH;
    g = (long)FR(1) <= 0 ? NULL : rt_proc_lookup((int)FR(1));
    if (g)
        p->pgid = g->pgid;
    else
        p->pgid = p->pid;
    return 0;
}

long sys_getpgid(u64 *frame)
{
    struct rt_proc *p = (long)FR(0) <= 0 ? rt_cur->proc
                                         : rt_proc_lookup((int)FR(0));

    return p ? (long)p->pgid : -ES_ESRCH;
}

long sys_set_robust_list(u64 *frame)
{
    if (!rt_cur->proc)
        return -ES_EINVAL;
    rt_cur->robust_head = FR(0);
    rt_cur->robust_len = (u32)FR(1);
    return 0;
}

long sys_get_robust_list(u64 *frame)
{
    long who = (long)FR(0);
    rt_task_t *t = NULL;
    void *uhead = (void *)FR(1), *ulen = (void *)FR(2);
    u64 head;
    u32 len;

    if (who <= 0) {
        t = rt_cur->proc ? rt_cur : NULL;
    } else {
        struct rt_proc *p = rt_proc_lookup((int)who);

        if (p) {
            t = p->leader;
        } else {
            unsigned int idx;
            rt_task_t *cand;

            for (cand = rt_ps_first(&idx); cand; cand = rt_ps_next(&idx)) {
                if (rt_task_is_live(cand) && cand->proc &&
                    cand->tid && cand->tid == (u64)who) {
                    t = cand;
                    break;
                }
            }
        }
    }
    if (!t)
        return -ES_ESRCH;
    head = t->robust_head;
    len = t->robust_len;
    if (!sys_access_ok(uhead, sizeof(head)) || (ulen && !sys_access_ok(ulen, sizeof(len))))
        return -ES_EFAULT;
    if (rt_copy_to_user(uhead, &head, sizeof(head)) ||
        (ulen && rt_copy_to_user(ulen, &len, sizeof(len))))
        return -ES_EFAULT;
    return 0;
}

long sys_uname(u64 *frame)
{
    static const char fields[6][65] = {
        "eshine-os", "eshine-os", "27.04", "eshine-rtos 27.04-dev",
        "aarch64", "(none)"
    };

    return sys_copy_to_user_checked((void *)FR(0), fields, sizeof(fields));
}

/* Exercise handlers on a private frame after the probe verified user text
 * is RX. No caller-supplied address is used for the negative tests. */
