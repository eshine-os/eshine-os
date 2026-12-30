/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "syscall/sys_internal.h"

/*
 * Static per-process RT queue. Entries are never coalesced; a full ring
 * rejects the sender with -EAGAIN. sigq_lock is a leaf lock: no calls out
 * while held. Standard signals (1..23) keep the coalescing bitmap face.
 */
static int sigq_has(const struct rt_proc *p, u32 sig)
{
    u32 r;

    for (r = 0; r < p->sigq_cnt; r++)
        if (p->sigq[(p->sigq_head + r) % RT_SIGQ_DEPTH].sig == sig)
            return 1;
    return 0;
}

static int sigq_push(struct rt_proc *p, u32 sig, u64 value, u32 code,
                     u32 sender)
{
    u32 idx;

    if (p->sigq_cnt >= RT_SIGQ_DEPTH)
        return -ES_EAGAIN;
    idx = (p->sigq_head + p->sigq_cnt) % RT_SIGQ_DEPTH;
    p->sigq[idx].sig = sig;
    p->sigq[idx].code = code;
    p->sigq[idx].value = value;
    p->sigq[idx].sender = sender;
    p->sigq_cnt++;
    p->sig_pending |= 1u << sig;
    p->sig_val[sig] = value;
    return 0;
}

/* Dequeue the oldest instance of sig; other signals keep their order. */
static int sigq_pop(struct rt_proc *p, u32 sig, struct rt_sigq_ent *out)
{
    u32 r, j;

    for (r = 0; r < p->sigq_cnt; r++) {
        u32 idx = (p->sigq_head + r) % RT_SIGQ_DEPTH;

        if (p->sigq[idx].sig != sig)
            continue;
        *out = p->sigq[idx];
        for (j = r; j + 1 < p->sigq_cnt; j++)
            p->sigq[(p->sigq_head + j) % RT_SIGQ_DEPTH] =
                p->sigq[(p->sigq_head + j + 1) % RT_SIGQ_DEPTH];
        p->sigq_cnt--;
        if (!p->sigq_cnt)
            p->sigq_head = 0;
        if (!sigq_has(p, sig))
            p->sig_pending &= ~(1u << sig);
        return 0;
    }
    return -1;
}

int rt_sig_action(struct rt_proc *p, u32 sig, u64 handler, u64 restorer,
                  u32 flags)
{
    if (!p || sig == 0 || sig >= RT_SIG_MAX)
        return -22;
    if (RT_SIG_FIXED & (1u << sig))
        return -ES_EINVAL;
    u64 d = rt_spin_lock(&p->sigq_lock);

    p->sig_hand[sig] = handler;
    p->sig_rest[sig] = restorer;
    p->sig_flags[sig] = flags & ES_SA_SUPPORTED;
    if (handler == RT_SIG_IGN) {
        struct rt_sigq_ent ignored;

        if (sig >= ES_SIGRT_MIN)
            while (!sigq_pop(p, sig, &ignored))
                ;
        p->sig_pending &= ~(1u << sig);
        rt_cur->sig_pending &= ~(1u << sig);
    }
    rt_spin_unlock(&p->sigq_lock, d);
    return 0;
}

static u32 sig_sender_pid(void)
{
    return rt_cur->proc ? (u32)rt_cur->proc->pid : 0;
}

static void sig_zero(void *dst, u64 n)
{
    u8 *d = dst;

    while (n--)
        *d++ = 0;
}

static void sig_wake_task_i(rt_task_t *t, int do_sched)
{
    u64 d;

    if (!t || t->state != RT_BLOCK)
        return;
    d = rt_daif_save();
    if (t->pend_qh && t->wait_src != RT_WSRC_MSG) {
        if (rt_timeout_unpend_checked(t)) {
            t->pend_deadline = 0;
            t->sig_intr = 1;
            rt_ready_push(t);
        }
    } else if (t->wait_mask) {
        t->wait_mask = 0;
        rt_ready_push(t);
    } else if (t->wait_src == RT_WSRC_HRTIMER) {
        t->sig_intr = 1;
        rt_ready_push(t);
    }
    rt_daif_load(d);
    if (do_sched && t->prio < rt_cur->prio)
        rt_sched();
}

static void sig_wake_task(rt_task_t *t)
{
    sig_wake_task_i(t, 1);
}

int rt_sig_kill(int pid, u32 sig)
{
    struct rt_proc *p = rt_proc_lookup(pid);
    int rc;

    if (sig == 0 || sig >= RT_SIG_MAX)
        return -22;
    if (!p)
        return -3;
    if (sig == RT_SIG_STOP)
        return -ES_ENOSYS;
    if (p->sig_hand[sig] == RT_SIG_IGN)
        return 0;
    if (sig >= ES_SIGRT_MIN) {
        u64 d = rt_spin_lock(&p->sigq_lock);

        rc = sigq_push(p, sig, 0, ES_SI_USER, sig_sender_pid());
        rt_spin_unlock(&p->sigq_lock, d);
        if (rc)
            return rc;
    } else {
        p->sig_pending |= 1u << sig;
        p->sig_val[sig] = 0;
        p->sig_code[sig] = ES_SI_USER;
        p->sig_sender[sig] = sig_sender_pid();
    }
    sig_wake_task(p->leader);
    return 0;
}

static long sig_deliver_common(long pid_or_tid, u32 sig, u64 value,
                               int do_sched)
{
    struct rt_proc *p;
    rt_task_t *t;

    if (sig == 0 || sig >= RT_SIG_MAX)
        return -22;
    if (sig == RT_SIG_STOP)
        return -ES_ENOSYS;
    /*
     * RT signals are process-queued (FIFO, no coalescing); only standard
     * signals may be steered to a private thread face by TID. The leader's
     * TID equals its PID, so a PID-targeted RT send must skip this search.
     */
    if (sig < ES_SIGRT_MIN) {
        t = rt_task_find_by_id((u64)pid_or_tid);
        if (t) {
            if (!t->proc)
                return -ES_ESRCH;
            if (t->proc->sig_hand[sig] == RT_SIG_IGN)
                return 0;
            t->sig_pending |= 1u << sig;
            t->sig_val = value;
            sig_wake_task_i(t, do_sched);
            return 0;
        }
    }
    p = rt_proc_lookup((int)pid_or_tid);
    if (!p)
        return -3;
    if (p->sig_hand[sig] == RT_SIG_IGN)
        return 0;
    if (sig >= ES_SIGRT_MIN) {
        u64 d = rt_spin_lock(&p->sigq_lock);
        int rc = sigq_push(p, sig, value, (u32)ES_SI_QUEUE, sig_sender_pid());

        rt_spin_unlock(&p->sigq_lock, d);
        if (rc)
            return rc;
    } else {
        p->sig_pending |= 1u << sig;
        p->sig_val[sig] = value;
        p->sig_code[sig] = (u32)ES_SI_QUEUE;
        p->sig_sender[sig] = sig_sender_pid();
    }
    sig_wake_task_i(p->leader, do_sched);
    return 0;
}

long rt_sig_queueinfo(long pid_or_tid, u32 sig, u64 value)
{
    return sig_deliver_common(pid_or_tid, sig, value, 1);
}

long rt_sig_queueinfo_ctx(long pid_or_tid, u32 sig, u64 value)
{
    return sig_deliver_common(pid_or_tid, sig, value, 0);
}

long rt_sig_timedwait(u32 sig, u64 ticks)
{
    struct rt_proc *p = rt_cur->proc;

    (void)ticks;
    if (sig == 0 || sig >= RT_SIG_MAX || (RT_SIG_FIXED & (1u << sig)))
        return -22;
    if (!p)
        return -22;
    if (rt_cur->sig_pending & (1u << sig)) {
        rt_cur->sig_pending &= ~(1u << sig);
        rt_cur->sig_val = 0;
        return (long)sig;
    }
    if ((p->sig_pending & ~p->sig_blocked) & (1u << sig)) {
        if (sig >= ES_SIGRT_MIN) {
            struct rt_sigq_ent ent;
            u64 d = rt_spin_lock(&p->sigq_lock);
            int rc = sigq_pop(p, sig, &ent);

            rt_spin_unlock(&p->sigq_lock, d);
            if (rc)
                return -11;
            p->sig_val[sig] = ent.value;
            return (long)sig;
        }
        p->sig_pending &= ~(1u << sig);
        p->sig_val[sig] = 0;
        return (long)sig;
    }
    return -11;
}

/* Restored SP must name a 16-aligned top inside a user data window. */
static int sig_sp_ok(u64 sp)
{
    return !(sp & 15) && sp >= 16 && rt_user_range(sp - 16, 16);
}

int rt_sig_deliver(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    u32 pend, sig, code, sender;
    u64 val, rest;
    int taskface = 0;

    if (!p)
        return 0;
    /* KILL takes priority even inside a handler. Process-directed signals
     * are consumed by the leader, matching the wakeup target. */
    pend = p->leader == rt_cur ? p->sig_pending : 0;
    if ((pend | rt_cur->sig_pending) & (1u << RT_SIG_KILL))
        return 128 + RT_SIG_KILL;
    if (p->sig_active)
        return 0;
    pend &= ~p->sig_blocked;
    if (rt_cur->sig_pending & ~p->sig_blocked) {
        pend = rt_cur->sig_pending & ~p->sig_blocked;
        taskface = 1;
    }
    if (!pend)
        return 0;
    sig = 1;
    while (sig < RT_SIG_MAX && !(pend & (1u << sig)))
        sig++;
    if (taskface) {
        rt_cur->sig_pending &= ~(1u << sig);
        val = rt_cur->sig_val;
        code = ES_SI_USER;
        sender = 0;
    } else if (sig >= ES_SIGRT_MIN) {
        struct rt_sigq_ent ent;
        u64 d = rt_spin_lock(&p->sigq_lock);
        int rc = sigq_pop(p, sig, &ent);

        rt_spin_unlock(&p->sigq_lock, d);
        if (rc)
            return 0;
        val = ent.value;
        code = ent.code;
        sender = ent.sender;
    } else {
        p->sig_pending &= ~(1u << sig);
        val = p->sig_val[sig];
        code = p->sig_code[sig];
        sender = p->sig_sender[sig];
    }
    if (p->sig_hand[sig] == RT_SIG_IGN)
        return 0;
    if (!p->sig_hand[sig])
        return (int)(128 + sig);
    {
        u32 i;

        for (i = 0; i < RT_FRAME_WORDS; i++)
            p->sig_saved[i] = frame[i];
    }
    /*
     * Save SP_EL0 separately. Sigreturn bypasses the handler epilogue and the
     * exception frame has no user SP slot.
     */
    p->sig_saved_usp = rt_cur->usp;
    if (p->sig_flags[sig] & ES_SA_SIGINFO) {
        u64 usp = p->sig_saved_usp, base;
        u8 *buf = (u8 *)p->sig_frame_buf;
        u8 *uc = buf + RT_SIGINFO_BYTES;
        u32 i;

        /*
         * The whole siginfo+ucontext frame is built kernel-side and pushed
         * below the interrupted user SP through one checked copy. A bad
         * stack terminates the process (139) instead of faulting the kernel.
         */
        if (usp < RT_SIGFRAME_BYTES + 16)
            return 139;
        base = (usp - RT_SIGFRAME_BYTES) & ~15ULL;
        if (!sys_access_ok((const void *)base, RT_SIGFRAME_BYTES))
            return 139;
        sig_zero(buf, RT_SIGFRAME_BYTES);
        *(u32 *)(buf + RT_SI_SIGNO_OFF) = sig;
        *(u32 *)(buf + RT_SI_CODE_OFF) = code;
        *(u32 *)(buf + RT_SI_PID_OFF) = sender;
        *(u64 *)(buf + RT_SI_VALUE_OFF) = val;
        *(u64 *)(uc + RT_UC_STACK_OFF) = usp;
        *(u64 *)(uc + RT_MC_REGS_OFF) = p->sig_saved[RT_FRAME_X(0)];
        for (i = 1; i < 31; i++)
            *(u64 *)(uc + RT_MC_REGS_OFF + 8 * i) = p->sig_saved[RT_FRAME_X(i)];
        *(u64 *)(uc + RT_MC_SP_OFF) = usp;
        *(u64 *)(uc + RT_MC_PC_OFF) = p->sig_saved[RT_FRAME_ELR];
        *(u64 *)(uc + RT_MC_PSTATE_OFF) = p->sig_saved[RT_FRAME_SPSR];
        *(u32 *)(uc + RT_MC_RESERVED_OFF) = RT_ARM64_CTX_MAGIC;
        *(u32 *)(uc + RT_MC_RESERVED_OFF + 4) = 4096;
        *(u64 *)(uc + RT_UC_SIGMASK_OFF) = p->sig_blocked;
        if (sys_copy_to_user_checked((void *)base, buf, RT_SIGFRAME_BYTES))
            return 139;
        frame[RT_FRAME_ELR] = p->sig_hand[sig];
        frame[RT_FRAME_X(0)] = sig;
        frame[RT_FRAME_X(1)] = base;                     /* x1 = siginfo_t * */
        frame[RT_FRAME_X(2)] = base + RT_SIGINFO_BYTES;  /* x2 = ucontext_t * */
        rest = p->sig_rest[sig];
        if (rest)
            frame[RT_FRAME_X(30)] = rest;
        p->sig_uc_va = base + RT_SIGINFO_BYTES;
        rt_cur->usp = base;
        p->sig_active = 1;
        return 0;
    }
    frame[RT_FRAME_ELR] = p->sig_hand[sig];
    frame[RT_FRAME_X(0)] = sig;
    frame[RT_FRAME_X(1)] = val;
    rest = p->sig_rest[sig];
    if (rest)
        frame[RT_FRAME_X(30)] = rest;
    p->sig_uc_va = 0;
    p->sig_active = 1;
    return 0;
}

long rt_sig_return(u64 *frame, int *fault)
{
    struct rt_proc *p = rt_cur->proc;
    long x0;
    u32 i;

    *fault = 0;
    if (!p || !p->sig_active)
        return -22;
    if (p->sig_uc_va) {
        /*
         * SA_SIGINFO: restore from the user-visible ucontext through checked
         * uaccess. The user may edit it, so PSTATE is reduced to NZCV (EL0t,
         * no debug/DAIF bits) and PC/SP must stay inside user windows; any
         * violation terminates the process with a fault record.
         */
        struct {
            u64 fault_address;
            u64 regs[31];
            u64 sp, pc, pstate;
            u64 _pad;
        } mc;

        if (sys_copy_from_user_checked(&mc,
                (const void *)(p->sig_uc_va + RT_UC_MCONTEXT_OFF),
                sizeof(mc))) {
            *fault = 1;
            return 0;
        }
        if (!sig_sp_ok(mc.sp) || !sys_access_ok((const void *)mc.pc, 4)) {
            *fault = 1;
            return 0;
        }
        frame[RT_FRAME_ELR] = mc.pc;
        frame[RT_FRAME_SPSR] = mc.pstate & RT_PSTATE_USER_MASK;
        frame[RT_FRAME_X(0)] = mc.regs[0];
        for (i = 1; i < 31; i++)
            frame[RT_FRAME_X(i)] = mc.regs[i];
        rt_cur->usp = mc.sp;
        x0 = (long)mc.regs[0];
    } else {
        for (i = 0; i < RT_FRAME_WORDS; i++)
            frame[i] = p->sig_saved[i];
        frame[RT_FRAME_SPSR] &= RT_PSTATE_USER_MASK;
        rt_cur->usp = p->sig_saved_usp;
        x0 = (long)frame[RT_FRAME_X(0)];
    }
    p->sig_active = 0;
    p->sig_uc_va = 0;
    if (p->sig_suspflag) {
        p->sig_blocked = p->sig_retmask;
        p->sig_suspflag = 0;
    }
    return x0;
}

/*
 * SA_RESTART policy for an interrupted restartable syscall: only rewind
 * when the signal about to be delivered carries SA_RESTART. Mirrors the
 * selection order of rt_sig_deliver.
 */
int rt_sig_restartable(void)
{
    struct rt_proc *p = rt_cur->proc;
    u32 pend, sig;

    if (!p)
        return 1;
    pend = p->leader == rt_cur ? p->sig_pending & ~p->sig_blocked : 0;
    if (rt_cur->sig_pending & ~p->sig_blocked)
        pend = rt_cur->sig_pending & ~p->sig_blocked;
    if (!pend)
        return 1;
    sig = 1;
    while (sig < RT_SIG_MAX && !(pend & (1u << sig)))
        sig++;
    if (sig >= RT_SIG_MAX || p->sig_hand[sig] <= RT_SIG_IGN)
        return 1;
    return (p->sig_flags[sig] & ES_SA_RESTART) != 0;
}

void rt_sig_fork(struct rt_proc *pp, struct rt_proc *cp)
{
    u32 i;

    for (i = 0; i < RT_SIG_MAX; i++) {
        cp->sig_hand[i] = pp->sig_hand[i];
        cp->sig_rest[i] = pp->sig_rest[i];
        cp->sig_flags[i] = pp->sig_flags[i];
    }
    cp->sig_blocked = pp->sig_blocked;
    cp->sig_pending = 0;
    cp->sig_active = 0;
    cp->sigq_head = 0;
    cp->sigq_cnt = 0;
    cp->sig_uc_va = 0;
}

struct rt_fx_poke {
    struct rt_proc *proc;
    u64 va;
    u64 delay;
};

static void fx_poker(void *arg)
{
    struct rt_fx_poke *pk = arg;

    rt_sleep_ticks(pk->delay);
    rt_futex_wake_key(pk->proc, pk->va, 1);
}

void rt_futex_poke(struct rt_proc *p, u64 va, u64 delay)
{
    static struct rt_fx_poke poke;

    poke.proc = p;
    poke.va = va;
    poke.delay = delay;
    if (!rt_task_create("fxpoke", fx_poker, &poke, 9))
        rt_puts("futex: poke spawn failed\n");
}
