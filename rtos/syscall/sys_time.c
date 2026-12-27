/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "sys_internal.h"

static struct rt_ptimer ptimer_pool[8];
/* Serialize syscall-side slot selection, publication, and retirement. */
static unsigned long ptimer_slots_lock;
/* Protected by ptimer_slots_lock. Detect replacement or rearming during copyout. */
static u64 timer_generation[8];
static u64 timer_retired[8];
/* Delivery runs outside the slot lock and can outlive deletion or rearm. */
static u32 delivering[RT_PROC_MAX];

bool rt_ptimer_idle(struct rt_proc *p)
{
    u64 d = rt_spin_lock(&ptimer_slots_lock);
    bool idle = !delivering[p->pid - 1];

    rt_spin_unlock(&ptimer_slots_lock, d);
    return idle;
}

static void ptimer_fire(void *arg, u64 generation)
{
    struct rt_ptimer *pt = arg;
    u64 d = rt_spin_lock(&ptimer_slots_lock);
    struct rt_proc *p = pt->owner;
    u32 tid, signo;
    u64 value;
    rt_task_t *t;

    /* An expiry claimed before delete or rearm belongs to the old slot. */
    if (timer_generation[pt - ptimer_pool] != generation)
        goto out;
    if (!p || !p->used || __atomic_load_n(&p->state, __ATOMIC_ACQUIRE) == RT_PROC_EXITING ||
        p->state == RT_PROC_ZOMBIE) {
        rt_timer_stop(&pt->tm);
        goto out;
    }
    t = pt->target_tid ? rt_task_find_by_id(pt->target_tid) : p->leader;
    if (!t)
        goto out;
    if (t->sig_pending & (1u << pt->signo)) {
        pt->overrun++;
        goto out;
    }
    tid = t->tid;
    signo = (u32)pt->signo;
    value = pt->value;
    delivering[p->pid - 1]++;
    rt_spin_unlock(&ptimer_slots_lock, d);
    rt_sig_queueinfo_ctx((long)tid, signo, value);
    d = rt_spin_lock(&ptimer_slots_lock);
    delivering[p->pid - 1]--;
out:
    rt_spin_unlock(&ptimer_slots_lock, d);
}

void sys_ptimer_exit_all(struct rt_proc *p)
{
    u64 d = rt_spin_lock(&ptimer_slots_lock);
    u32 i;

    for (i = 0; i < 8; i++)
        if (ptimer_pool[i].owner == p) {
            rt_timer_stop(&ptimer_pool[i].tm);
            ptimer_pool[i].owner = NULL;
            timer_generation[i]++;
            timer_retired[i]++;
        }
    rt_spin_unlock(&ptimer_slots_lock, d);
}

long sys_clock_gettime(u64 *frame)
{
    u64 ts[2], ns;

    if (FR(0) > ES_CLOCK_MONOTONIC)
        return -ES_EINVAL;
    ns = FR(0) == ES_CLOCK_REALTIME ? rt_time_real_ns() : rt_time_mono_ns();
    ts[0] = ns / 1000000000ULL;
    ts[1] = ns % 1000000000ULL;
    return sys_copy_to_user_checked((void *)FR(1), ts, sizeof(ts));
}

long sys_clock_settime(u64 *frame)
{
    u64 ts[2];

    if (FR(0) != ES_CLOCK_REALTIME)
        return -ES_EINVAL;
    if (!rt_cur->proc ||
        !(__atomic_load_n(&rt_cur->proc->caps, __ATOMIC_ACQUIRE) & CAP_TIME_SET))
        return -ES_EPERM;
    if (sys_copy_from_user_checked(ts, (const void *)FR(1), sizeof(ts)))
        return -ES_EFAULT;
    if ((s64)ts[0] < 0 || ts[1] >= 1000000000ULL || ts[0] > 9000000000ULL)
        return -ES_EINVAL;
    rt_timekeeper_set_realtime(ts[0] * 1000000000ULL + ts[1]);
    return 0;
}

long sys_clock_getres(u64 *frame)
{
    const u64 ts[2] = { 0, 1 };

    if (FR(0) > ES_CLOCK_MONOTONIC)
        return -ES_EINVAL;
    return sys_copy_to_user_checked((void *)FR(1), ts, sizeof(ts));
}

long sys_clock_nanosleep(u64 *frame)
{
    u64 clockid = FR(0);
    u64 flags = FR(1);
    const void *ureq = (const void *)FR(2);
    void *urem = (void *)FR(3);
    u64 req[2], req_ns, mono_ns, real_ns, now_cyc, delta_cyc, deadline_cyc;
    int rc;

    if (clockid > ES_CLOCK_MONOTONIC || (flags & ~((u64)ES_TIMER_ABSTIME)))
        return -ES_EINVAL;
    if (sys_copy_from_user_checked(req, ureq, sizeof(req)))
        return -ES_EFAULT;
    if ((s64)req[0] < 0 || req[1] >= 1000000000ULL)
        return -ES_EINVAL;
    if (req[0] > ((~0ULL) - req[1]) / 1000000000ULL)
        return -ES_EINVAL;
    req_ns = req[0] * 1000000000ULL + req[1];

    rt_time_read_snapshot(&mono_ns, &real_ns, &now_cyc);
    if (flags & ES_TIMER_ABSTIME) {
        u64 base_ns = (clockid == ES_CLOCK_REALTIME) ? real_ns : mono_ns;

        if (req_ns <= base_ns)
            return 0;
        delta_cyc = rt_ns_to_cycles_ceil(req_ns - base_ns);
    } else {
        if (req_ns == 0)
            return 0;
        delta_cyc = rt_ns_to_cycles_ceil(req_ns);
    }
    deadline_cyc = (now_cyc > (~0ULL) - delta_cyc) ? ~0ULL : (now_cyc + delta_cyc);

    /* Preserve the absolute deadline across console checkpoints. */
    if (sys_console_program() && !(flags & ES_TIMER_ABSTIME)) {
        u64 quantum = rt_ns_to_cycles_ceil(1000000000ULL / RT_HZ);

        while (now_cyc < deadline_cyc && deadline_cyc - now_cyc > quantum) {
            sys_console_check(frame);
            rc = rt_hrtimer_sleep_until(now_cyc + quantum, (u32)clockid, 0, 0);
            if (rc)
                goto remaining;
            rt_time_read_snapshot(NULL, NULL, &now_cyc);
        }
    }
    rc = rt_hrtimer_sleep_until(deadline_cyc, (u32)clockid,
                                (u8)((flags & ES_TIMER_ABSTIME) ? 1u : 0u),
                                (flags & ES_TIMER_ABSTIME) ? req_ns : 0ULL);
remaining:
    if (rc == -ES_EINTR && !(flags & ES_TIMER_ABSTIME) && urem) {
        u64 rem_ts[2], rem_cyc, rem_ns;

        rt_time_read_snapshot(NULL, NULL, &now_cyc);
        rem_cyc = (deadline_cyc > now_cyc) ? (deadline_cyc - now_cyc) : 0ULL;
        rem_ns = rt_cycles_to_ns(rem_cyc);
        rem_ts[0] = rem_ns / 1000000000ULL;
        rem_ts[1] = rem_ns % 1000000000ULL;
        if (sys_copy_to_user_checked(urem, rem_ts, sizeof(rem_ts)))
            return -ES_EFAULT;
    }
    return rc;
}

long sys_nanosleep(u64 *frame)
{
    u64 ts[2], ticks;

    if (sys_copy_from_user_checked(ts, (const void *)FR(0), sizeof(ts)))
        return -ES_EFAULT;
    if (sys_ts_to_ticks_ceil(ts, &ticks) || ticks == __INT64_MAX__)
        return -ES_EINVAL;
    if (ticks == 0)
        return 0;
    if (sys_console_program()) {
        u64 end = rt_ticks + ticks + 1;

        while ((s64)(end - rt_ticks) > 0) {
            sys_console_check(frame);
            rt_sleep_ticks(1);
        }
    } else {
        rt_sleep_ticks(ticks + 1);
    }
    return 0;
}

long sys_gettimeofday(u64 *frame)
{
    void *utv = (void *)FR(0);
    u64 tv[2], ns;

    if (!utv)
        return 0;
    ns = rt_time_real_ns();
    tv[0] = ns / 1000000000ULL;
    tv[1] = (ns % 1000000000ULL) / 1000ULL;
    return sys_copy_to_user_checked(utv, tv, sizeof(tv));
}

static struct rt_ptimer *ptimer_find(struct rt_proc *p, u64 id)
{
    if (id == 0 || id > 8u || ptimer_pool[id - 1].owner != p)
        return NULL;
    return &ptimer_pool[id - 1];
}

static struct rt_ptimer *ptimer_free_slot(void)
{
    u32 i;

    for (i = 0; i < 8; i++)
        if (!ptimer_pool[i].owner)
            return &ptimer_pool[i];
    return NULL;
}

static struct rt_ptimer *itimer_find(struct rt_proc *p)
{
    u32 i;

    for (i = 0; i < 8; i++)
        if (ptimer_pool[i].owner == p && ptimer_pool[i].is_itimer)
            return &ptimer_pool[i];
    return NULL;
}

static void ptimer_snapshot(const struct rt_ptimer *pt, u64 spec[4])
{
    u64 now = rt_ticks;
    u64 interval = pt ? pt->interval_ns : 0;
    u64 deadline = pt ? rt_timer_deadline(&pt->tm) : 0;
    u64 remaining = deadline > now ? (deadline - now) * RT_TICK_NS : 0;

    spec[0] = interval / 1000000000ULL;
    spec[1] = interval % 1000000000ULL;
    spec[2] = remaining / 1000000000ULL;
    spec[3] = remaining % 1000000000ULL;
}

static void ptimer_arm(struct rt_ptimer *pt, const u64 spec[4])
{
    u64 interval = spec[0] * 1000000000ULL + spec[1];
    u64 value = spec[2] * 1000000000ULL + spec[3];

    rt_timer_stop(&pt->tm);
    pt->interval_ns = interval;
    if (value) {
        u64 ticks = value / RT_TICK_NS + !!(value % RT_TICK_NS);

        rt_timer_start(&pt->tm, ticks ? ticks : 1, interval != 0,
                       timer_generation[pt - ptimer_pool] + 1);
    }
}

long sys_timer_create(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    struct {
        u64 value;
        u32 signo, notify, tid, pad;
    } ev;
    struct rt_ptimer *pt;
    u64 d, id;
    long status;

    if (!p || FR(0) > 1u)
        return -ES_EINVAL;
    if (sys_copy_from_user_checked(&ev, (const void *)FR(1), sizeof(ev)) ||
        !sys_access_ok((void *)FR(2), sizeof(id)))
        return -ES_EFAULT;
    if (ev.notify != 4 || ev.signo == 0 || ev.signo >= RT_SIG_MAX)
        return -ES_EINVAL;

    if (ev.signo == RT_SIG_STOP)
        return -ES_ENOSYS;

    /* No slot is published until its ID has reached user space. */
    d = rt_spin_lock(&ptimer_slots_lock);
select_slot:
    if (p->state != RT_PROC_RUN) {
        status = -ES_ESRCH;
        goto out;
    }
    pt = ptimer_free_slot();
    if (!pt) {
        status = -ES_ENOMEM;
        goto out;
    }
    id = (u64)(pt - ptimer_pool) + 1;
    rt_spin_unlock(&ptimer_slots_lock, d);
    if (sys_copy_to_user_checked((void *)FR(2), &id, sizeof(id)))
        return -ES_EFAULT;
    d = rt_spin_lock(&ptimer_slots_lock);
    if (pt->owner || p->state != RT_PROC_RUN)
        goto select_slot;
    status = 0;
    timer_generation[id - 1]++;
    pt->slot = (int)(id - 1);
    pt->interval_ns = 0;
    pt->overrun = 0;
    pt->is_itimer = 0;
    pt->value = ev.value;
    pt->signo = (int)ev.signo;
    pt->target_tid = ev.tid;
    rt_timer_init(&pt->tm, ptimer_fire, pt);
    pt->owner = p;
out:
    rt_spin_unlock(&ptimer_slots_lock, d);
    return status;
}

long sys_timer_delete(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    u64 d = rt_spin_lock(&ptimer_slots_lock);
    struct rt_ptimer *pt = p ? ptimer_find(p, FR(0)) : NULL;

    if (pt) {
        rt_timer_stop(&pt->tm);
        pt->owner = NULL;
        timer_generation[pt - ptimer_pool]++;
        timer_retired[pt - ptimer_pool]++;
    }
    rt_spin_unlock(&ptimer_slots_lock, d);
    return pt ? 0 : -ES_EINVAL;
}

long sys_timer_settime(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    void *uold = (void *)FR(3);
    u64 id = FR(0), d, spec[4], old[4];
    struct rt_ptimer *pt;

    if (!p || !id || id > 8)
        return -ES_EINVAL;
    if (sys_copy_from_user_checked(spec, (const void *)FR(2), sizeof(spec)))
        return -ES_EFAULT;
    d = rt_spin_lock(&ptimer_slots_lock);
    pt = ptimer_find(p, id);
    if (!pt) {
        rt_spin_unlock(&ptimer_slots_lock, d);
        return -ES_EINVAL;
    }
    while (uold) {
        u64 generation = timer_generation[id - 1];
        u64 retired = timer_retired[id - 1];

        ptimer_snapshot(pt, old);
        rt_spin_unlock(&ptimer_slots_lock, d);
        if (sys_copy_to_user_checked(uold, old, sizeof(old)))
            return -ES_EFAULT;
        d = rt_spin_lock(&ptimer_slots_lock);
        if (generation == timer_generation[id - 1])
            break;
        /* Refresh the snapshot on rearm, never follow a recycled ID. */
        if (retired != timer_retired[id - 1]) {
            rt_spin_unlock(&ptimer_slots_lock, d);
            return -ES_EINVAL;
        }
    }
    ptimer_arm(pt, spec);
    timer_generation[id - 1]++;
    rt_spin_unlock(&ptimer_slots_lock, d);
    return 0;
}

long sys_timer_gettime(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    u64 d = rt_spin_lock(&ptimer_slots_lock);
    struct rt_ptimer *pt = p ? ptimer_find(p, FR(0)) : NULL;
    u64 spec[4];

    if (pt)
        ptimer_snapshot(pt, spec);
    rt_spin_unlock(&ptimer_slots_lock, d);
    if (!pt)
        return -ES_EINVAL;
    return sys_copy_to_user_checked((void *)FR(1), spec, sizeof(spec));
}

long sys_timer_getoverrun(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    u64 d = rt_spin_lock(&ptimer_slots_lock);
    struct rt_ptimer *pt = p ? ptimer_find(p, FR(0)) : NULL;
    long status = -ES_EINVAL;

    if (pt) {
        status = (long)pt->overrun;
        pt->overrun = 0;
    }
    rt_spin_unlock(&ptimer_slots_lock, d);
    return status;
}

long sys_setitimer(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    struct rt_ptimer *pt;
    void *uold = (void *)FR(2);
    u64 d, spec[4], old[4];
    long status = 0;

    if (!p || (long)FR(0) != 0)
        return -ES_EINVAL;
    if (sys_copy_from_user_checked(spec, (const void *)FR(1), sizeof(spec)))
        return -ES_EFAULT;

    d = rt_spin_lock(&ptimer_slots_lock);
snapshot_again:
    if (p->state != RT_PROC_RUN) {
        status = -ES_ESRCH;
        goto out;
    }
    pt = itimer_find(p);
    if (uold)
        ptimer_snapshot(pt, old);
    if (!pt)
        pt = ptimer_free_slot();
    if (!pt) {
        status = -ES_ENOMEM;
        goto out;
    }
    if (uold) {
        u64 generation = timer_generation[pt - ptimer_pool];

        rt_spin_unlock(&ptimer_slots_lock, d);
        if (sys_copy_to_user_checked(uold, old, sizeof(old)))
            return -ES_EFAULT;
        d = rt_spin_lock(&ptimer_slots_lock);
        if (generation != timer_generation[pt - ptimer_pool] ||
            p->state != RT_PROC_RUN || (!pt->owner && itimer_find(p)))
            goto snapshot_again;
    }
    if (!pt->owner) {
        pt->is_itimer = 1;
        pt->signo = 14;
        pt->target_tid = 0;
        pt->value = 0;
        pt->overrun = 0;
        rt_timer_init(&pt->tm, ptimer_fire, pt);
        pt->owner = p;
    }
    ptimer_arm(pt, spec);
    timer_generation[pt - ptimer_pool]++;
out:
    rt_spin_unlock(&ptimer_slots_lock, d);
    return status;
}

long sys_getitimer(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    u64 d, spec[4];

    if (!p || (long)FR(0) != 0)
        return -ES_EINVAL;
    d = rt_spin_lock(&ptimer_slots_lock);
    ptimer_snapshot(itimer_find(p), spec);
    rt_spin_unlock(&ptimer_slots_lock, d);
    return sys_copy_to_user_checked((void *)FR(1), spec, sizeof(spec));
}
