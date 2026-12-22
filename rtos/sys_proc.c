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

long sys_exit(u64 *frame)
{
    long code = (long)FR(0);
    struct rt_proc *p = rt_cur->proc;

    rt_msg_abandon_task(rt_cur);
    rt_fd_abandon_task(rt_cur);
    if (p) {
        u64 d;

        if (p->leader != rt_cur) {
            rt_thr_exit();
            __builtin_unreachable();
        }
        rt_robust_exit_walk(p, rt_cur);
        /* cancel task pins before dropping the table */
        rt_thr_group_kill(p);
        sys_ptimer_exit_all(p);
        rt_fd_close_all(p);
        rt_proc_exit(p, (int)code);

        d = rt_spin_lock(&proc_wait_lock);

        __atomic_store_n(&p->state, RT_PROC_ZOMBIE, __ATOMIC_RELEASE);
        rt_task_wake_all(RT_PROC_BIT);
        rt_spin_unlock(&proc_wait_lock, d);
    }
    rt_task_exit();
    __builtin_unreachable();
}

long sys_wait4(u64 *frame)
{
    struct rt_proc *parent = rt_cur->proc;
    long pid = (long)FR(0);
    void *ust = (void *)FR(1);
    bool nohang = FR(2) & 1u;

    if (!parent || pid <= 0)
        return -ES_EINVAL;
    for (;;) {
        u64 d = rt_spin_lock(&proc_wait_lock);
        int code;
        struct rt_proc *z = rt_proc_zombie_find((int)pid, &code);

        if (z) {
            u64 status = (u32)code;
            u32 slot = (u32)z->pid - 1;

            if (ust) {
                u64 generation = reap_generation[slot];

                rt_spin_unlock(&proc_wait_lock, d);
                if (sys_copy_to_user_checked(ust, &status, sizeof(status)))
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
            return pid;
        }
        if (rt_proc_child_alive(parent, (int)pid) <= 0) {
            rt_spin_unlock(&proc_wait_lock, d);
            return -10;
        }
        if (nohang) {
            rt_spin_unlock(&proc_wait_lock, d);
            return 0;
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

    if (!pp)
        return -ES_EINVAL;
    if (!(pp->caps & CAP_SPAWN))
        return -1;
    if (rt_proc_child_count(pp) >= pp->max_child)
        return -ES_EAGAIN;
    if (rt_proc_create(NULL, &cp) < 0)
        return -ES_EAGAIN;
    if (rt_proc_fork_as(pp, cp) < 0) {
        rt_proc_exit(cp, 0);
        rt_proc_reap(cp);
        return -ES_ENOMEM;
    }
    ct = rt_task_prepare_el0("child", NULL, NULL, rt_cur->prio + 1,
                             (void *)rt_cur->usp);
    if (!ct) {
        rt_proc_exit(cp, 0);
        rt_proc_reap(cp);
        return -ES_EAGAIN;
    }
    cp->parent = pp->pid;
    rt_fd_fork(pp, cp);
    rt_sig_fork(pp, cp);
    {
        u64 *dst = (u64 *)(void *)ct->sp;
        u32 i;

        for (i = 0; i < 272 / 8; i++)
            dst[i] = frame[i];
        dst[2] = RT_FORK_MAGIC;
    }
    rt_fp_fork_copy(ct, rt_cur);
    ct->usp = rt_cur->usp;
    ct->tpidr_el0 = rt_cur->tpidr_el0;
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
        rt_crash_record(rt_cur->proc, frame, 0, frame[0], 0, 139u);
        frame[2] = 139;
        sys_exit(frame);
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
    if (ch && ch < rt_cur->proc->max_child)
        rt_cur->proc->max_child = ch;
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

static void k_selftest(void)
{
    u64 sum = 0;
    unsigned int i;

    for (i = 0; i < 100; i++) {
        sum += i;
        __asm__ volatile("" : "+r"(sum));
        uart_putc('.');
    }
    if (sum == 4950)
        rt_puts("\nselftest OK\n");
    else
        rt_puts("\nselftest FAIL\n");
}

static const char *wsrc_name(u32 w)
{
    static const char *const n[] = {
        [RT_WSRC_NONE]    = "-",
        [RT_WSRC_RX]      = "rx",
        [RT_WSRC_SEM]     = "sem",
        [RT_WSRC_MUT]     = "mut",
        [RT_WSRC_FUTX]    = "futx",
        [RT_WSRC_FPI]     = "fpi",
        [RT_WSRC_MSG]     = "msg",
        [RT_WSRC_SLEEP]   = "slep",
        [RT_WSRC_HRTIMER] = "hrt",
    };

    return w < (u32)(sizeof(n) / sizeof(n[0])) && n[w] ? n[w] : "?";
}

static void k_ps(void)
{
    unsigned int idx;
    rt_task_t *t = rt_ps_first(&idx);
    rt_puts("ps: task table (prio 0 high)\n");
    while (t) {
        if (t->state != RT_FREE && t->state != RT_DEAD) {
            rt_puts("  ");
            rt_puts(t->name);
            rt_puts(" prio ");
            rt_puts_u64("", t->prio, "");
            rt_puts("  ");
            rt_puts(rt_state_name(t->state));
            rt_puts(" blk ");
            rt_puts(wsrc_name(t->wait_src));
            rt_puts(" stk ");
            if (idx < RT_POOL_MAX)
                rt_puts_u64("", rt_cur_stack_margin(idx), "");
            else
                rt_puts("-");
            rt_puts("\n");
        }
        t = rt_ps_next(&idx);
    }
}

static void k_stackcheck(void)
{
    unsigned int idx = 0;
    int bad = 0;
    rt_task_t *t = rt_ps_first(&idx);

    while (t) {
        if (t->state != RT_FREE && t->state != RT_DEAD &&
            idx < RT_POOL_MAX) {
            rt_puts("stk: ");
            rt_puts(t->name);
            rt_puts_u64(" margin ", rt_cur_stack_margin(idx), "\n");
            if (rt_stack_slot_ok(idx) == 0) {
                rt_puts("stk: magic BAD in ");
                rt_puts(t->name);
                rt_puts("\n");
                bad = 1;
            }
        }
        t = rt_ps_next(&idx);
    }
    if (!bad)
        rt_puts("stk: magic ok\n");
}

static void k_spawned_task(void *arg)
{
    rt_puts((const char *)arg);
    rt_puts(": hello from task\n");
}

static void k_spawn(const char *uname)
{
    static char spawn_name[12];
    const char *nm = uname;
    unsigned int i;

    for (i = 0; i < sizeof(spawn_name) - 1 && nm[i]; i++)
        spawn_name[i] = nm[i];
    spawn_name[i] = '\0';
    if (i == 0) {
        rt_puts("usage: spawn <name>\n");
    } else if (!rt_task_create(spawn_name, k_spawned_task, spawn_name, 8)) {
        rt_puts("spawn: pool full\n");
    }
}

static void k_fpstat(void)
{
    rt_puts_u64("lazy: ", rt_fp_stat_total(), " switches, ");
    rt_puts_u64("", rt_fp_saves, " fp-saves\n");
}

static long sys_demo_string(long id, u64 uptr, u32 period)
{
    char args[64];

    if (sys_copy_in_str(args, uptr, sizeof(args)))
        return -ES_EFAULT;
    switch (id) {
    case RT_U_SPAWN:    k_spawn(args); break;
    case RT_U_LOGLEVEL: k_loglevel_args(args); break;
    case RT_U_LOGCTRL:  k_logctrl(args); break;
    case RT_U_HAM_ADD:  return k_ham_add(args, period);
    case RT_U_HAM_BEAT: return k_ham_beat(args);
    }
    return 0;
}

static int syscall_fault_probe(void);

long sys_demo(u64 *frame)
{
    long id = (long)FR(0);

    switch (id) {
    case RT_U_HAM_ARM:
    case RT_U_HAM_POLL:
    case RT_U_HAM_EXIT:
    case RT_U_HAM_ADD:
    case RT_U_HAM_LS:
        if (!rt_cur->proc || !(rt_cur->proc->caps & CAP_HAM_ADMIN))
            return -ES_EPERM;
        break;
    case RT_U_PSCIDEMO:
    case RT_U_PSCIOFF:
    case RT_U_PSCIRESET:
        if (!rt_cur->proc || !(rt_cur->proc->caps & CAP_XVM_ADMIN))
            return -ES_EPERM;
        break;
    case RT_U_SPAWN:
        if (!rt_cur->proc || !(rt_cur->proc->caps & CAP_SPAWN))
            return -ES_EPERM;
        break;
    }
    switch (id) {
    case RT_U_HAM_ARM: {
        struct ham_policy policy;

        if (sys_copy_from_user_checked(&policy, (const void *)FR(1), sizeof(policy)))
            return -ES_EFAULT;
        return k_ham_arm(&policy, FR(2), FR(3));
    }
    case RT_U_HAM_POLL:
    case RT_U_HAM_EXIT:
        return k_ham_event(id == RT_U_HAM_EXIT, FR(1));
    case RT_U_SECPROBE:
        if (!rt_cur->proc || !sys_mmap_prot_ok(FR(2)))
            return -ES_EINVAL;
        if (rt_as_secprobe(rt_cur->proc, FR(1), (u32)FR(2)))
            return -1;
        return (FR(2) & ES_PROT_EXEC) ? syscall_fault_probe() : 0;
    case RT_U_SELFTEST:  k_selftest();   break;
    case RT_U_PS:         k_ps();         break;
    case RT_U_SPAWN:
    case RT_U_LOGLEVEL:
    case RT_U_LOGCTRL:
    case RT_U_HAM_ADD:
    case RT_U_HAM_BEAT:
        return sys_demo_string(id, FR(1), (u32)FR(2));
    case RT_U_FP:
        if (rt_task_create("fptest", rt_fp_task, NULL, 12))
            rt_puts("fp: task spawned\n");
        else
            rt_puts("fp: pool full\n");
        break;
    case RT_U_SEMDEMO:    rt_demo_sem();   break;
    case RT_U_MUTEXDEMO:  rt_demo_mutex(); break;
    case RT_U_PIDEMO:     rt_demo_pi();    break;
    case RT_U_FPDUAL:     rt_demo_fpdual();break;
    case RT_U_EVENTDEMO:  rt_demo_event(); break;
    case RT_U_QUEUEDEMO:  rt_demo_queue(); break;
    case RT_U_SMPDEMO:    rt_demo_smp();   break;
    case RT_U_SMPSTAT:    rt_demo_smpstat(); break;
    case RT_U_IPIDEMO:    rt_demo_ipi();   break;
    case RT_U_FPSMP:      rt_demo_fpsmp(); break;
    case RT_U_TMODEMO:    rt_demo_tmo();   break;
    case RT_U_SWTDEMO:    rt_demo_swt();   break;
    case RT_U_IRQDEMO:    rt_demo_irq();   break;
    case RT_U_LOWDEMO:    rt_demo_low();   break;
    case RT_U_STKDEMO:    rt_demo_stk();   break;
    case RT_U_STACKCHECK: k_stackcheck(); break;
    case RT_U_OVERFLOW:  rt_demo_overflow(); break;
    case RT_U_FPSTAT:     k_fpstat();      break;
    case RT_U_HB:
        rt_puts_u64("rtos: alive tick=", rt_ticks, "\n");
        break;
    case RT_U_SLEEP:
        rt_sleep_ticks((u64)FR(1) * RT_HZ);
        break;
    case RT_U_IPCDEMO:
        if (!rt_task_create("ipcspin", rt_msg_demo_spinner,
                            (void *)30UL, 6))
            rt_puts("ipc: spinner full\n");
        if (!rt_task_create("ipcsrv", rt_msg_demo_server, NULL, 20))
            rt_puts("ipc: server full\n");
        break;
    case RT_U_PULSEDEMO:
        if (!rt_task_create("pulsesrv", rt_msg_pulse_server, NULL, 8))
            rt_puts("ipc: pulse server full\n");
        break;
    case RT_U_LONGDEMO:
        if (!rt_task_create("longsrv", rt_msg_long_server, NULL, 8))
            rt_puts("ipc: long server full\n");
        break;
    case RT_U_CALLTRACE:
        rt_calltrace();
        break;
    case RT_U_ABORTDEMO:
        if (!rt_task_create("abortsrv", rt_msg_abort_server, NULL, 8))
            rt_puts("ipc: abort server full\n");
        break;
    case RT_U_FUPOKE:
        rt_futex_poke(rt_cur->proc, FR(1), FR(2) ? FR(2) : 30);
        break;
    case RT_U_APS:
        rt_aps_demo();
        break;
    case RT_U_MPART_ALLOC:
        return rt_mpart_alloc("mpdemo", (u32)FR(1));
    case RT_U_MPART_ATTACH:
        rt_mpart_attach(rt_cur->proc, (int)FR(1));
        break;
    case RT_U_MPART_FREE:
        rt_mpart_free((int)FR(1));
        break;
    case RT_U_TASK_PRIO: {
        struct rt_proc *p = rt_cur->proc;
        u64 who = FR(1);
        unsigned int idx;
        rt_task_t *cand;

        if (!p)
            return -ES_EINVAL;
        if (!who)
            return (long)__atomic_load_n(&rt_cur->prio, __ATOMIC_RELAXED);
        for (cand = rt_ps_first(&idx); cand; cand = rt_ps_next(&idx)) {
            if (cand->state != RT_FREE && cand->state != RT_DEAD &&
                cand->state != RT_CREATING && cand->proc == p &&
                cand->tid == who)
                return (long)__atomic_load_n(&cand->prio, __ATOMIC_RELAXED);
        }
        return -ES_ESRCH;
    }
    case RT_U_LOGDEMO:    k_logdemo(FR(1)); break;
    case RT_U_LOGMODS:    k_logmods();      break;
    case RT_U_LOGDUMP:    k_logdump();      break;
    case RT_U_HAM_LS:      k_ham_ls();    break;
    case RT_U_DBGDEMO:     k_dbgdemo();   break;
    case RT_U_PSCIDEMO:    k_pscidemo();  break;
    case RT_U_PSCIOFF:     k_pscioff();   break;
    case RT_U_PSCIRESET:   k_pscireset(); break;
    case RT_U_PARTS:
        rt_cpart_show();
        rt_mpart_show();
        break;
    case RT_U_CRASHINFO:
        if (!rt_cur->proc || rt_cur->proc->caps != CAP_ALL)
            return -1;
        if (FR(1))
            rt_kdump_show(true);
        else
            rt_crash_show();
        break;
    case RT_U_HEALTH:
        rt_health_show();
        break;

    default:
        return -ES_EINVAL;
    }
    return 0;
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
            if (cand->state != RT_FREE && cand->state != RT_DEAD &&
                cand->state != RT_CREATING && cand->proc &&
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
    t->cpu = (mask & 1u) ? 0 : 1;  /* Takes effect on the next enqueue. */
    return 0;
}

long sys_sched_getaffinity(u64 *frame)
{
    rt_task_t *t = sched_target((long)FR(0), NULL);
    u32 mask;

    if (!t)
        return -ES_ESRCH;
    mask = 1u << t->cpu;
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
    rt_task_t *t = sched_target((long)FR(1), NULL);
    long n = (long)FR(2);

    if ((long)FR(0) != 0)
        return -ES_EINVAL;
    if (!t || n < -20 || n > 19)
        return -ES_EINVAL;
    sched_apply_prio(t, (u32)(n < 0 ? 16 - ((-n + 1) >> 1)
                                    : 16 + (n >> 1) + (n & 1)));
    return 0;
}

long sys_getpriority(u64 *frame)
{
    rt_task_t *t = sched_target((long)FR(1), NULL);

    if ((long)FR(0) != 0 || !t)
        return -ES_EINVAL;
    return (long)t->base_prio >= 16 ? ((long)t->base_prio - 16) * 2
                                    : -((17 - (long)t->base_prio) * 2);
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
    p->sig_blocked = (u32)mask;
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
                if (cand->state != RT_FREE && cand->state != RT_DEAD &&
                    cand->state != RT_CREATING && cand->proc &&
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
static int syscall_fault_probe(void)
{
    extern char __user_start[];
    u64 args[34] = {0};
    u64 *frame = args;
    u64 rx = (u64)__user_start;

    FR(0) = 0;
    if (sys_nanosleep(frame) != -ES_EFAULT ||
        sys_name_open(frame) != -ES_EFAULT ||
        sys_futex(frame) != -ES_EFAULT ||
        sys_timer_create(frame) != -ES_EFAULT ||
        sys_setitimer(frame) != -ES_EFAULT)
        return -1;
    FR(0) = 1;
    if (sys_timer_settime(frame) != -ES_EFAULT)
        return -1;
    FR(0) = 0;
    FR(1) = rx;
    if (sys_clock_gettime(frame) != -ES_EFAULT ||
        sys_clock_getres(frame) != -ES_EFAULT ||
        sys_getcpu(frame) != -ES_EFAULT ||
        sys_sigaltstack(frame) != -ES_EFAULT ||
        sys_getitimer(frame) != -ES_EFAULT)
        return -1;
    FR(0) = rx;
    if (sys_uname(frame) != -ES_EFAULT)
        return -1;
    rt_puts("secprobe: syscall EFAULT ok\n");
    return 0;
}
