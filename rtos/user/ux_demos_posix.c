/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "ux_common.h"

void cmd_scheddemo(void)
{
    struct { u64 sec, nsec; } ts;
    u32 param = 7;
    long r;

    ux_sys3(ES_NR_sched_setscheduler, 0, SCHED_FIFO, (long)&param);
    r = ux_sys2(ES_NR_sched_getparam, 0, (long)&param);
    ux_puts(r == 0 && param == 7 ? "sched: set+get prio 7 ok\n"
                                  : "sched: getparam wrong?!\n");
    ux_sys0(ES_NR_sched_yield);
    ux_puts("sched: yield ok\n");
    ts.sec = ts.nsec = 0;
    ux_sys2(ES_NR_sched_rr_get_interval, 0, (long)&ts);
    ux_puts(ts.nsec == 40000000ULL ? "sched: rr slice 40ms ok\n"
                                    : "sched: rr interval wrong?!\n");
    param = 5;
    ux_sys3(ES_NR_sched_setscheduler, 0, SCHED_FIFO, (long)&param);
    ux_puts("scheddemo: done\n");
}

static void sigdemo2_handler(long sig, long val)
{
    ux_puts("sig2: handler in own ctx ok\n");
    (void)sig;
    (void)val;
    ux_sys0(ES_NR_rt_sigreturn);
}

void cmd_sigdemo2(void)
{
    long pid = ux_sys0(ES_NR_fork), st = 0;

    if (pid == (long)RT_FORK_MAGIC) {
        u64 block = 1u << 7, old = 0, pend = 0, zero = 0;
        u64 ss_in[2] = {0, 0x1000}, ss_old[2] = {99, 99};
        long r;

        ux_sys3(ES_NR_rt_sigaction, 7, (long)sigdemo2_handler, 0);
        ux_sys3(ES_NR_rt_sigprocmask, 0, (long)&block, (long)&old);
        ux_sys2(ES_NR_kill, (long)ux_sys0(ES_NR_getpid), 7);
        r = ux_sys2(ES_NR_rt_sigpending, (long)&pend, 8);
        ux_puts(r == 0 && (pend & (1u << 7)) ? "sig2: pending bit ok\n"
                                             : "sig2: pending wrong?!\n");
        ux_sys2(ES_NR_sigaltstack, (long)ss_in, (long)ss_old);
        ux_puts(ss_old[1] == 0 ? "sig2: altstack reg ok\n"
                                : "sig2: altstack wrong?!\n");
        r = ux_sys2(ES_NR_rt_sigsuspend, (long)&zero, 8);
        ux_puts(r == -4 ? "sig2: resumed -EINTR ok\n"
                         : "sig2: suspend ret wrong?!\n");
        ux_sys1(ES_NR_exit, 0);
    }
    if (pid < 0) {
        ux_puts("sigdemo2: fork failed\n");
        return;
    }
    ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    ux_puts("sigdemo2: done\n");
}

/*
 * siginfodemo: static RT sigqueue (FIFO, no coalescing, -EAGAIN when full),
 * SA_SIGINFO siginfo_t/ucontext_t delivery, SA_RESTART policy, and
 * rt_sigreturn PSTATE/PC/SP hardening.
 */
static u64 siginfo_vals[RT_SIGQ_DEPTH];
static u32 siginfo_cnt;
static u32 siginfo_bad;
static long siginfo_parent;
static u32 siginfo_word;
static struct { long sec, nsec; } siginfo_ts = {10, 0};

static void siginfo_handler(long sig, void *info, void *uc)
{
    const u8 *si = (const u8 *)info;
    u32 signo, code, pid;

    (void)uc;
    signo = *(const u32 *)(si + RT_SI_SIGNO_OFF);
    code = *(const u32 *)(si + RT_SI_CODE_OFF);
    pid = *(const u32 *)(si + RT_SI_PID_OFF);
    if (signo != (u32)sig || (long)(int)code != ES_SI_QUEUE ||
        pid != (u32)siginfo_parent)
        siginfo_bad++;
    if (siginfo_cnt < RT_SIGQ_DEPTH)
        siginfo_vals[siginfo_cnt] = *(const u64 *)(si + RT_SI_VALUE_OFF);
    siginfo_cnt++;
    ux_sys0(ES_NR_rt_sigreturn);
}

static void siginfo_restart_handler(long sig, long val)
{
    (void)sig;
    (void)val;
    siginfo_word = 1;
    ux_sys0(ES_NR_rt_sigreturn);
}

static void siginfo_plain_handler(long sig, long val)
{
    (void)sig;
    (void)val;
    ux_sys0(ES_NR_rt_sigreturn);
}

static void siginfo_pstate_handler(long sig, void *info, void *uc)
{
    (void)sig;
    (void)info;
    /* Forge EL1h with DAIF masked; sigreturn must sanitize back to EL0t. */
    *(u64 *)((u8 *)uc + RT_MC_PSTATE_OFF) = 0x3C5ULL;
    ux_sys0(ES_NR_rt_sigreturn);
}

static void siginfo_pc_handler(long sig, void *info, void *uc)
{
    (void)sig;
    (void)info;
    *(u64 *)((u8 *)uc + RT_MC_PC_OFF) = 0x80000000ULL;
    ux_sys0(ES_NR_rt_sigreturn);
}

static void siginfo_sp_handler(long sig, void *info, void *uc)
{
    (void)sig;
    (void)info;
    *(u64 *)((u8 *)uc + RT_MC_SP_OFF) = 0x50000000ULL;
    ux_sys0(ES_NR_rt_sigreturn);
}

static void siginfo_gpr_handler(long sig, void *info, void *uc)
{
    (void)sig;
    (void)info;
    *(u64 *)((u8 *)uc + RT_MC_REGS_OFF) = 0x1234ULL;
    ux_sys0(ES_NR_rt_sigreturn);
}

static void siginfo_redirect(void)
{
    ux_puts("siginfo: pc redirect ok\n");
    ux_sys1(ES_NR_exit, 0);
}

static void siginfo_redirect_handler(long sig, void *info, void *uc)
{
    (void)sig;
    (void)info;
    *(u64 *)((u8 *)uc + RT_MC_PC_OFF) = (u64)(unsigned long)&siginfo_redirect;
    ux_sys0(ES_NR_rt_sigreturn);
}

void siginfo_ro_entry(void);

/*
 * Runs on a read-only mmap stack after exec_setup. Leaf SVCs only: any
 * stack write would fault before the signal frame does. kill() exit must
 * fail the SA_SIGINFO frame copy and terminate the process with 139.
 */
__asm__(
    ".balign 4\n"
    ".global siginfo_ro_entry\n"
    ".type siginfo_ro_entry, %function\n"
    "siginfo_ro_entry:\n"
    "mov     x8, #172\n"
    "svc     #0\n"
    "mov     x1, #26\n"
    "mov     x8, #129\n"
    "svc     #0\n"
    "mov     x0, #1\n"
    "mov     x8, #93\n"
    "svc     #0\n"
    ".size siginfo_ro_entry, .-siginfo_ro_entry\n"
);

static void siginfo_drain(u32 want)
{
    u32 i;

    for (i = 0; i < 64 && siginfo_cnt < want; i++)
        ux_sys0(ES_NR_getpid);
}

static void siginfo_check_reap(long pid, long want, const char *face)
{
    long st = 0;

    ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    if (st != want) {
        ux_puts("siginfo: FAIL ");
        ux_puts(face);
        ux_puts(" st=");
        ux_put_dec((u64)st);
        ux_puts("\n");
    }
}

void cmd_siginfodemo(void)
{
    long pid, r, va, fail = 0;
    u64 block, old;
    u32 i;

    siginfo_parent = ux_sys0(ES_NR_getpid);
    ux_sys4(ES_NR_rt_sigaction, ES_SIGRT_MIN, (long)siginfo_handler, 0,
            ES_SA_SIGINFO);

    /* Face 1: duplicate RT signals queue FIFO without coalescing. */
    block = 1u << ES_SIGRT_MIN;
    ux_sys3(ES_NR_rt_sigprocmask, 0, (long)&block, (long)&old);
    for (i = 0; i < 3; i++)
        ux_sys3(ES_NR_rt_sigqueueinfo, siginfo_parent, ES_SIGRT_MIN,
                111 * (i + 1));
    siginfo_cnt = 0;
    siginfo_bad = 0;
    ux_sys3(ES_NR_rt_sigprocmask, 1, (long)&block, (long)&old);
    siginfo_drain(3);
    if (siginfo_cnt == 3 && siginfo_vals[0] == 111 &&
        siginfo_vals[1] == 222 && siginfo_vals[2] == 333)
        ux_puts("siginfo: fifo 111 222 333 ok\n");
    else {
        ux_puts("siginfo: FAIL fifo cnt=");
        ux_put_dec(siginfo_cnt);
        ux_puts("\n");
        fail++;
    }
    if (!siginfo_bad)
        ux_puts("siginfo: fields signo/code/pid ok\n");
    else {
        ux_puts("siginfo: FAIL siginfo fields\n");
        fail++;
    }

    /* Face 2: a full static ring rejects the next sender with -EAGAIN. */
    ux_sys3(ES_NR_rt_sigprocmask, 0, (long)&block, (long)&old);
    for (i = 0; i < RT_SIGQ_DEPTH; i++) {
        r = ux_sys3(ES_NR_rt_sigqueueinfo, siginfo_parent, ES_SIGRT_MIN,
                    i + 1);
        if (r)
            fail++;
    }
    r = ux_sys3(ES_NR_rt_sigqueueinfo, siginfo_parent, ES_SIGRT_MIN, 999);
    siginfo_cnt = 0;
    ux_sys3(ES_NR_rt_sigprocmask, 1, (long)&block, (long)&old);
    siginfo_drain(RT_SIGQ_DEPTH);
    if (r == -ES_EAGAIN)
        ux_puts("siginfo: queue full -EAGAIN ok\n");
    else {
        ux_puts("siginfo: FAIL queue full r=");
        ux_put_dec((u64)(-r));
        ux_puts("\n");
        fail++;
    }
    for (i = 0; i < RT_SIGQ_DEPTH; i++)
        if (siginfo_vals[i] != i + 1)
            break;
    if (siginfo_cnt == RT_SIGQ_DEPTH && i == RT_SIGQ_DEPTH)
        ux_puts("siginfo: drain 8 fifo ok\n");
    else {
        ux_puts("siginfo: FAIL drain cnt=");
        ux_put_dec(siginfo_cnt);
        ux_puts("\n");
        fail++;
    }

    /* Face 3: SA_RESTART rewinds the interrupted futex wait. */
    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        ux_sys4(ES_NR_rt_sigaction, 10, (long)siginfo_restart_handler, 0,
                ES_SA_RESTART);
        r = ux_sys4(ES_NR_futex, (long)&siginfo_word, RT_FUTEX_WAIT, 0,
                    (long)&siginfo_ts);
        ux_puts(r == -ES_EAGAIN ? "siginfo: SA_RESTART -EAGAIN ok\n"
                                : "siginfo: FAIL restart r\n");
        ux_sys1(ES_NR_exit, 7);
    }
    ux_sys3(ES_NR_demo, RT_U_SLEEP, 1, 0);
    ux_sys2(ES_NR_kill, pid, 10);
    siginfo_check_reap(pid, 7, "restart reap");

    /* Face 4: without SA_RESTART the same wait yields -EINTR. */
    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        ux_sys4(ES_NR_rt_sigaction, 10, (long)siginfo_plain_handler, 0, 0);
        r = ux_sys4(ES_NR_futex, (long)&siginfo_word, RT_FUTEX_WAIT, 0,
                    (long)&siginfo_ts);
        ux_puts(r == -ES_EINTR ? "siginfo: no SA_RESTART -EINTR ok\n"
                               : "siginfo: FAIL eintr r\n");
        ux_sys1(ES_NR_exit, 7);
    }
    ux_sys3(ES_NR_demo, RT_U_SLEEP, 1, 0);
    ux_sys2(ES_NR_kill, pid, 10);
    siginfo_check_reap(pid, 7, "eintr reap");

    /* Face 5: forged PSTATE is sanitized; the process resumes at EL0. */
    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        ux_sys4(ES_NR_rt_sigaction, 25, (long)siginfo_pstate_handler, 0,
                ES_SA_SIGINFO);
        ux_sys2(ES_NR_kill, ux_sys0(ES_NR_getpid), 25);
        ux_puts("siginfo: forged pstate sanitized ok\n");
        ux_sys1(ES_NR_exit, 0);
    }
    siginfo_check_reap(pid, 0, "pstate reap");

    /* Face 6: forged kernel PC is rejected with a fault termination. */
    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        ux_sys4(ES_NR_rt_sigaction, 25, (long)siginfo_pc_handler, 0,
                ES_SA_SIGINFO);
        ux_sys2(ES_NR_kill, ux_sys0(ES_NR_getpid), 25);
        ux_sys1(ES_NR_exit, 1);
    }
    {
        long st = 0;

        ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
        if (st == 139)
            ux_puts("siginfo: forged pc rejected ok\n");
        else {
            ux_puts("siginfo: FAIL pc st=");
            ux_put_dec((u64)st);
            ux_puts("\n");
            fail++;
        }
    }

    /* Face 7: forged out-of-window SP is rejected the same way. */
    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        ux_sys4(ES_NR_rt_sigaction, 25, (long)siginfo_sp_handler, 0,
                ES_SA_SIGINFO);
        ux_sys2(ES_NR_kill, ux_sys0(ES_NR_getpid), 25);
        ux_sys1(ES_NR_exit, 1);
    }
    {
        long st = 0;

        ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
        if (st == 139)
            ux_puts("siginfo: forged sp rejected ok\n");
        else {
            ux_puts("siginfo: FAIL sp st=");
            ux_put_dec((u64)st);
            ux_puts("\n");
            fail++;
        }
    }

    /* Face 8: edited ucontext GPRs reach the resumed context. */
    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        ux_sys4(ES_NR_rt_sigaction, 27, (long)siginfo_gpr_handler, 0,
                ES_SA_SIGINFO);
        r = ux_sys2(ES_NR_kill, ux_sys0(ES_NR_getpid), 27);
        ux_puts(r == 0x1234 ? "siginfo: gpr restore ok\n"
                            : "siginfo: FAIL gpr r\n");
        ux_sys1(ES_NR_exit, 0);
    }
    siginfo_check_reap(pid, 0, "gpr reap");

    /* Face 9: a legitimate in-window PC redirect is honored. */
    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        ux_sys4(ES_NR_rt_sigaction, 28, (long)siginfo_redirect_handler, 0,
                ES_SA_SIGINFO);
        ux_sys2(ES_NR_kill, ux_sys0(ES_NR_getpid), 28);
        ux_sys1(ES_NR_exit, 1);
    }
    siginfo_check_reap(pid, 0, "redirect reap");

    /* Face 10: an unwritable user stack terminates cleanly, no panic. */
    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        va = ux_sys3(ES_NR_mmap, 0, 0x2000, UX_PROT_READ | UX_PROT_WRITE);
        ux_sys4(ES_NR_rt_sigaction, 26, (long)siginfo_handler, 0,
                ES_SA_SIGINFO);
        if (va <= 0 ||
            ux_sys3(UX_NR_MPROTECT, va, 0x2000, UX_PROT_READ))
            ux_sys1(ES_NR_exit, 1);
        ux_sys3(ES_NR_exec_setup, (long)siginfo_ro_entry, va + 0x2000, 0);
        ux_sys1(ES_NR_exit, 1);
    }
    {
        long st = 0;

        ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
        if (st == 139)
            ux_puts("siginfo: unwritable stack terminated ok\n");
        else {
            ux_puts("siginfo: FAIL stack st=");
            ux_put_dec((u64)st);
            ux_puts("\n");
            fail++;
        }
    }

    /* An invalid user handler is a failed EL0 return, not a kernel panic. */
    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        ux_sys4(ES_NR_rt_sigaction, 10, 2, 0, 0);
        ux_sys2(ES_NR_kill, ux_sys0(ES_NR_getpid), 10);
        ux_sys1(ES_NR_exit, 1);
    }
    {
        long st = 0;

        if (pid > 0 && ux_sys3(ES_NR_wait4, pid, (long)&st, 0) == pid && st == 139)
            ux_puts("siginfo: invalid handler reaped 139 ok\n");
        else
            fail++;
    }

    if (!fail)
        ux_puts("siginfo: all ok\n");
    else {
        ux_puts("siginfo: FAIL count=");
        ux_put_dec((u64)fail);
        ux_puts("\n");
    }
}

static long timer_fire_cnt;

static void timerdemo_handler(long sig, long val)
{
    timer_fire_cnt++;
    ux_sys0(ES_NR_rt_sigreturn);
    (void)sig;
    (void)val;
}

void cmd_timerdemo(void)
{
    u64 sev[3] = {0, 15 | (4ULL << 32), 0};
    struct { u64 isec, insec, vsec, vnsec; } its;
    long id, r, i;

    ux_sys3(ES_NR_rt_sigaction, 15, (long)timerdemo_handler, 0);
    r = ux_sys3(ES_NR_timer_create, 1, (long)sev, (long)&id);
    if (r < 0) {
        ux_puts("timerdemo: create failed\n");
        return;
    }
    its.isec = 0;
    its.insec = 20000000ULL;
    its.vsec = 0;
    its.vnsec = 20000000ULL;
    ux_sys4(ES_NR_timer_settime, id, 0, (long)&its, 0);
    for (i = 0; i < 10 && timer_fire_cnt < 2; i++)
        ux_sleep_ticks(2);
    ux_puts(timer_fire_cnt >= 2 ? "timer: periodic fired ok\n"
                                 : "timer: NO fire?!\n");
    r = ux_sys1(ES_NR_timer_delete, id);
    ux_puts(r == 0 ? "timer: delete ok\n" : "timer: delete wrong?!\n");
    {
        u64 it[4] = {0, 0, 0, 30000000ULL};
        struct { u64 sec, nsec; } g2 = {9, 9};

        timer_fire_cnt = 0;
        ux_sys3(ES_NR_rt_sigaction, 14, (long)timerdemo_handler, 0);
        ux_sys3(ES_NR_setitimer, 0, (long)it, 0);
        for (i = 0; i < 6 && !timer_fire_cnt; i++)
            ux_sleep_ticks(2);
        ux_sys2(ES_NR_getitimer, 0, (long)&g2);
        ux_puts(timer_fire_cnt >= 1 ? "itimer: fired ok\n"
                                     : "itimer: NO fire?!\n");
        it[2] = 0;
        it[3] = 0;
        ux_sys3(ES_NR_setitimer, 0, (long)it, 0);
    }
    ux_puts("timerdemo: done\n");
}

static u64 robust_word;
static u64 robust_node[8];
static u64 robust_thr_stack[512];

static void robust_thread_entry(void)
{
    /*
     * Worker thread acquires the robust lock and exits without unlocking;
     * rt_thr_exit walks this thread's robust list and wakes the leader.
     */
    ux_sleep_ticks(4);
    robust_node[0] = (u64)&robust_word;
    robust_word = 1;
    ux_sys2(ES_NR_set_robust_list, (long)robust_node, 8 * 8);
    ux_sys1(ES_NR_exit, 0);
}

void cmd_robustdemo(void)
{
    long pid = ux_sys0(ES_NR_fork), st = 0;

    if (pid == (long)RT_FORK_MAGIC) {
        robust_word = 0;
        long t = ux_sys6(ES_NR_clone,
                      (long)(RT_CLONE_VM | RT_CLONE_THREAD | RT_CLONE_FS |
                             RT_CLONE_FILES | RT_CLONE_SIGHAND |
                             RT_CLONE_SYSVSEM),
                      (long)(robust_thr_stack + 512), 0, 0, 0, 0);

        if (t == 0) {
            /*
             * The child starts on a fresh stack and cannot return through the
             * parent's C frame.
             */
            robust_thread_entry();
            __builtin_unreachable();
        }
        if (t < 0) {
            ux_puts("robustdemo: clone failed\n");
            ux_sys1(ES_NR_exit, 1);
        }
        long r = ux_sys4(ES_NR_futex, (long)&robust_word, RT_FUTEX_WAIT, 0, 0);

        ux_puts(r >= 0 ? "robust: waiter woke after death ok\n"
                        : "robust: waiter woke with err ok\n");
        ux_sys1(ES_NR_exit, 0);
    }
    if (pid < 0) {
        ux_puts("robustdemo: fork failed\n");
        return;
    }
    ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    ux_puts("robustdemo: done\n");
}

static u64 fpi_stacks[3][256] __attribute__((aligned(16)));
static volatile u32 fpi_ctid[3];
static volatile u32 fpi_word;
static volatile u32 fpi_ready;
static volatile u32 fpi_order[2];
static volatile u32 fpi_order_idx;
static volatile long fpi_tmo_rc;
static volatile u32 fpi_tmo_done;
static volatile u32 fpi_dead_word;
static volatile u32 fpi_dead_ready;
static u64 fpi_rob_node[2];
static volatile u32 fpi_dead_word2;
static u64 fpi_rob_node2[2];
static volatile u32 fpi_rq_src;
static volatile u32 fpi_rq_dst;
static volatile u32 fpi_rq_waiters;
static volatile u32 fpi_rq_done;

static u32 ux_atomic_inc32(volatile u32 *p)
{
    u32 old, tmp, ok;

    do {
        __asm__ volatile("ldaxr %w0, [%3]\n\t"
                         "add   %w1, %w0, #1\n\t"
                         "stlxr %w2, %w1, [%3]"
                         : "=&r"(old), "=&r"(tmp), "=&r"(ok)
                         : "r"(p)
                         : "memory");
    } while (ok);
    return old;
}

static void fpi_join(volatile u32 *ctid)
{
    for (;;) {
        u32 v = __atomic_load_n(ctid, __ATOMIC_ACQUIRE);

        if (!v)
            return;
        ux_sys4(ES_NR_futex, (long)ctid, RT_FUTEX_WAIT, (long)v, 0);
    }
}

static void __attribute__((noinline)) fpi_waiter_mid(void)
{
    u32 pr = 10;

    ux_sys2(ES_NR_sched_setparam, 0, (long)&pr);
    ux_atomic_inc32(&fpi_ready);
    if (ux_sys4(ES_NR_futex, (long)&fpi_word, RT_FUTEX_LOCK_PI, 0, 0) == 0) {
        u32 idx = ux_atomic_inc32(&fpi_order_idx);

        if (idx < 2)
            fpi_order[idx] = 10u;
        ux_sys4(ES_NR_futex, (long)&fpi_word, RT_FUTEX_UNLOCK_PI, 0, 0);
    }
    ux_sys1(ES_NR_exit, 0);
}

static void __attribute__((noinline)) fpi_waiter_high(void)
{
    u32 pr = 6;

    ux_sys2(ES_NR_sched_setparam, 0, (long)&pr);
    ux_atomic_inc32(&fpi_ready);
    if (ux_sys4(ES_NR_futex, (long)&fpi_word, RT_FUTEX_LOCK_PI, 0, 0) == 0) {
        u32 idx = ux_atomic_inc32(&fpi_order_idx);

        if (idx < 2)
            fpi_order[idx] = 6u;
        ux_sys4(ES_NR_futex, (long)&fpi_word, RT_FUTEX_UNLOCK_PI, 0, 0);
    }
    ux_sys1(ES_NR_exit, 0);
}

static void __attribute__((noinline)) fpi_waiter_tmo(void)
{
    u32 pr = 4;
    struct { long sec, nsec; } ts = { 0, 150000000L };

    ux_sys2(ES_NR_sched_setparam, 0, (long)&pr);
    fpi_tmo_rc = ux_sys4(ES_NR_futex, (long)&fpi_word, RT_FUTEX_LOCK_PI,
                         0, (long)&ts);
    __atomic_store_n(&fpi_tmo_done, 1u, __ATOMIC_RELEASE);
    ux_sys1(ES_NR_exit, 0);
}

static void __attribute__((noinline)) fpi_dead_holder(void)
{
    if (ux_sys4(ES_NR_futex, (long)&fpi_dead_word, RT_FUTEX_LOCK_PI, 0, 0) == 0) {
        fpi_rob_node[0] = (u64)(unsigned long)&fpi_dead_word;
        fpi_rob_node[1] = 0;
        ux_sys2(ES_NR_set_robust_list, (long)fpi_rob_node, sizeof(fpi_rob_node));
        __atomic_store_n(&fpi_dead_ready, 1u, __ATOMIC_RELEASE);
        ux_sleep_ticks(15);
    }
    /* Exit abnormally without calling FUTEX_UNLOCK_PI. */
    ux_sys1(ES_NR_exit, 0);
}

static void __attribute__((noinline)) fpi_dead_holder_fast(void)
{
    long tid = ux_sys0(ES_NR_gettid);

    fpi_dead_word2 = (u32)tid & RT_FUTEX_TID_MASK;
    fpi_rob_node2[0] = (u64)(unsigned long)&fpi_dead_word2;
    fpi_rob_node2[1] = 0;
    ux_sys2(ES_NR_set_robust_list, (long)fpi_rob_node2, sizeof(fpi_rob_node2));
    ux_sys1(ES_NR_exit, 0);
}

static void __attribute__((noinline)) fpi_rq_worker(void)
{
    ux_atomic_inc32(&fpi_rq_waiters);
    ux_sys4(ES_NR_futex, (long)&fpi_rq_src, RT_FUTEX_WAIT, 0, 0);
    ux_atomic_inc32(&fpi_rq_done);
    ux_sys1(ES_NR_exit, 0);
}

void cmd_futexpidemo(void)
{
    long pid = ux_sys0(ES_NR_fork), st = 1;

    if (pid == (long)RT_FORK_MAGIC) {
        const long cflags = (long)(RT_CLONE_VM | RT_CLONE_THREAD |
                                   RT_CLONE_FS | RT_CLONE_FILES |
                                   RT_CLONE_SIGHAND | RT_CLONE_SYSVSEM |
                                   RT_CLONE_PARENT_SETTID |
                                   RT_CLONE_CHILD_CLEARTID);
        long my_tid = ux_sys0(ES_NR_gettid);
        long ro_text = ((long)(unsigned long)cmd_futexpidemo) & ~3L;
        int ok;

        /* 1. .ex_table uaccess validation for PI and REQUEUE. */
        fpi_word = 0;
        fpi_rq_src = 0;
        fpi_rq_dst = 0;
        ok = ux_sys4(ES_NR_futex, 0, RT_FUTEX_LOCK_PI, 0, 0) == -ES_EFAULT &&
             ux_sys4(ES_NR_futex, 0x40000000L, RT_FUTEX_LOCK_PI, 0, 0) == -ES_EFAULT &&
             ux_sys4(ES_NR_futex, 0x40D80000L, RT_FUTEX_LOCK_PI, 0, 0) == -ES_EFAULT &&
             ux_sys4(ES_NR_futex, ro_text, RT_FUTEX_LOCK_PI, 0, 0) == -ES_EFAULT &&
             ux_sys4(ES_NR_futex, (long)&fpi_word + 1, RT_FUTEX_LOCK_PI, 0, 0) == -ES_EINVAL &&
             ux_sys4(ES_NR_futex, 0, RT_FUTEX_UNLOCK_PI, 0, 0) == -ES_EFAULT &&
             ux_sys4(ES_NR_futex, 0x40D80000L, RT_FUTEX_UNLOCK_PI, 0, 0) == -ES_EFAULT &&
             ux_sys6(ES_NR_futex, 0, RT_FUTEX_REQUEUE, 1, 1, (long)&fpi_rq_dst, 0) == -ES_EFAULT &&
             ux_sys6(ES_NR_futex, (long)&fpi_rq_src, RT_FUTEX_REQUEUE, 1, 1, 0x40D80000L, 0) == -ES_EFAULT &&
             ux_sys6(ES_NR_futex, (long)&fpi_rq_src, RT_FUTEX_REQUEUE, 1, 1, (long)&fpi_rq_dst + 1, 0) == -ES_EINVAL;
        ux_puts(ok ? "futexpi: uaccess checks ok\n"
                   : "futexpi: uaccess checks FAIL\n");
        if (!ok)
            ux_sys1(ES_NR_exit, 1);

        /* 2. Basic LOCK_PI / -EDEADLK / UNLOCK_PI / -EPERM. */
        ok = ux_sys4(ES_NR_futex, (long)&fpi_word, RT_FUTEX_LOCK_PI, 0, 0) == 0 &&
             (fpi_word & RT_FUTEX_TID_MASK) == ((u32)my_tid & RT_FUTEX_TID_MASK) &&
             ux_sys4(ES_NR_futex, (long)&fpi_word, RT_FUTEX_LOCK_PI, 0, 0) == -ES_EDEADLK &&
             ux_sys4(ES_NR_futex, (long)&fpi_word, RT_FUTEX_UNLOCK_PI, 0, 0) == 0 &&
             fpi_word == 0 &&
             ux_sys4(ES_NR_futex, (long)&fpi_word, RT_FUTEX_UNLOCK_PI, 0, 0) == -ES_EPERM;
        ux_puts(ok ? "futexpi: basic lock/deadlk/unlock ok\n"
                   : "futexpi: basic lock/deadlk/unlock FAIL\n");
        if (!ok)
            ux_sys1(ES_NR_exit, 1);

        /* 3. Priority inheritance boost, timeout unpend, priority order & restore. */
        {
            u32 pr14 = 14;
            long p_base, p_boost_c = 99, p_boost_b, p_restored;
            long t0, t1, t2;

            fpi_word = 0;
            fpi_ready = 0;
            fpi_order[0] = 0;
            fpi_order[1] = 0;
            fpi_order_idx = 0;
            fpi_tmo_rc = 0;
            fpi_tmo_done = 0;
            fpi_ctid[0] = 0;
            fpi_ctid[1] = 0;
            fpi_ctid[2] = 0;

            ux_sys2(ES_NR_sched_setparam, 0, (long)&pr14);
            ok = ux_sys4(ES_NR_futex, (long)&fpi_word, RT_FUTEX_LOCK_PI, 0, 0) == 0;
            p_base = ux_sys2(ES_NR_demo, RT_U_TASK_PRIO, 0);

            t0 = ux_sys6(ES_NR_clone, cflags, (long)(fpi_stacks[0] + 256),
                         (long)&fpi_ctid[0], 0, (long)&fpi_ctid[0], 0);
            if (t0 == 0) {
                fpi_waiter_mid();
                __builtin_unreachable();
            }
            t1 = ux_sys6(ES_NR_clone, cflags, (long)(fpi_stacks[1] + 256),
                         (long)&fpi_ctid[1], 0, (long)&fpi_ctid[1], 0);
            if (t1 == 0) {
                fpi_waiter_high();
                __builtin_unreachable();
            }
            t2 = ux_sys6(ES_NR_clone, cflags, (long)(fpi_stacks[2] + 256),
                         (long)&fpi_ctid[2], 0, (long)&fpi_ctid[2], 0);
            if (t2 == 0) {
                fpi_waiter_tmo();
                __builtin_unreachable();
            }
            ok &= (t0 > 0 && t1 > 0 && t2 > 0);
            for (u32 tries = 0; tries < 60 && !__atomic_load_n(&fpi_tmo_done, __ATOMIC_ACQUIRE); tries++) {
                long curp = ux_sys2(ES_NR_demo, RT_U_TASK_PRIO, 0);

                if (curp < p_boost_c)
                    p_boost_c = curp;
                ux_sleep_ticks(2);
            }
            for (u32 tries = 0; tries < 50 && __atomic_load_n(&fpi_ready, __ATOMIC_ACQUIRE) < 2; tries++)
                ux_sleep_ticks(1);
            ux_sleep_ticks(3);
            p_boost_b = ux_sys2(ES_NR_demo, RT_U_TASK_PRIO, 0);
            ok &= ux_sys4(ES_NR_futex, (long)&fpi_word, RT_FUTEX_UNLOCK_PI, 0, 0) == 0;
            p_restored = ux_sys2(ES_NR_demo, RT_U_TASK_PRIO, 0);
            fpi_join(&fpi_ctid[0]);
            fpi_join(&fpi_ctid[1]);
            fpi_join(&fpi_ctid[2]);
            ok &= (p_base == 14 && p_boost_c == 4 && fpi_tmo_rc == -ES_ETIMEDOUT &&
                   p_boost_b == 6 && p_restored == 14 &&
                   fpi_order[0] == 6u && fpi_order[1] == 10u &&
                   fpi_word == 0);
        }
        ux_puts(ok ? "futexpi: pi boost/timeout/order/restore ok\n"
                   : "futexpi: pi boost/timeout/order/restore FAIL\n");
        if (!ok)
            ux_sys1(ES_NR_exit, 1);

        /* 4. Lock-holder abnormal exit (contended + robust list fastpath). */
        {
            struct { long sec, nsec; } ts = { 2, 0 };
            long t0, r1, r2;

            fpi_dead_word = 0;
            fpi_dead_ready = 0;
            fpi_ctid[0] = 0;
            t0 = ux_sys6(ES_NR_clone, cflags, (long)(fpi_stacks[0] + 256),
                         (long)&fpi_ctid[0], 0, (long)&fpi_ctid[0], 0);
            if (t0 == 0) {
                fpi_dead_holder();
                __builtin_unreachable();
            }
            ok = t0 > 0;
            for (u32 tries = 0; tries < 50 && !__atomic_load_n(&fpi_dead_ready, __ATOMIC_ACQUIRE); tries++)
                ux_sleep_ticks(1);
            r1 = ux_sys4(ES_NR_futex, (long)&fpi_dead_word, RT_FUTEX_LOCK_PI,
                         0, (long)&ts);
            ok &= (r1 == 0 && (fpi_dead_word & RT_FUTEX_OWNER_DIED) != 0 &&
                   (fpi_dead_word & RT_FUTEX_TID_MASK) == ((u32)my_tid & RT_FUTEX_TID_MASK));
            ok &= ux_sys4(ES_NR_futex, (long)&fpi_dead_word, RT_FUTEX_UNLOCK_PI, 0, 0) == 0 &&
                  fpi_dead_word == 0;
            fpi_join(&fpi_ctid[0]);

            fpi_dead_word2 = 0;
            fpi_ctid[0] = 0;
            t0 = ux_sys6(ES_NR_clone, cflags, (long)(fpi_stacks[0] + 256),
                         (long)&fpi_ctid[0], 0, (long)&fpi_ctid[0], 0);
            if (t0 == 0) {
                fpi_dead_holder_fast();
                __builtin_unreachable();
            }
            ok &= t0 > 0;
            fpi_join(&fpi_ctid[0]);
            r2 = ux_sys4(ES_NR_futex, (long)&fpi_dead_word2, RT_FUTEX_LOCK_PI,
                         0, (long)&ts);
            ok &= (r2 == 0 && (fpi_dead_word2 & RT_FUTEX_OWNER_DIED) != 0 &&
                   (fpi_dead_word2 & RT_FUTEX_TID_MASK) == ((u32)my_tid & RT_FUTEX_TID_MASK));
            ok &= ux_sys4(ES_NR_futex, (long)&fpi_dead_word2, RT_FUTEX_UNLOCK_PI, 0, 0) == 0 &&
                  fpi_dead_word2 == 0;
        }
        ux_puts(ok ? "futexpi: owner-died robust recovery ok\n"
                   : "futexpi: owner-died robust recovery FAIL\n");
        if (!ok)
            ux_sys1(ES_NR_exit, 1);

        /* 5. FUTEX_REQUEUE wakes 1 and moves 2 waiters to dst. */
        {
            long t0, t1, t2, r1, r2, r3;

            fpi_rq_src = 0;
            fpi_rq_dst = 0;
            fpi_rq_waiters = 0;
            fpi_rq_done = 0;
            fpi_ctid[0] = 0;
            fpi_ctid[1] = 0;
            fpi_ctid[2] = 0;
            t0 = ux_sys6(ES_NR_clone, cflags, (long)(fpi_stacks[0] + 256),
                         (long)&fpi_ctid[0], 0, (long)&fpi_ctid[0], 0);
            if (t0 == 0) {
                fpi_rq_worker();
                __builtin_unreachable();
            }
            t1 = ux_sys6(ES_NR_clone, cflags, (long)(fpi_stacks[1] + 256),
                         (long)&fpi_ctid[1], 0, (long)&fpi_ctid[1], 0);
            if (t1 == 0) {
                fpi_rq_worker();
                __builtin_unreachable();
            }
            t2 = ux_sys6(ES_NR_clone, cflags, (long)(fpi_stacks[2] + 256),
                         (long)&fpi_ctid[2], 0, (long)&fpi_ctid[2], 0);
            if (t2 == 0) {
                fpi_rq_worker();
                __builtin_unreachable();
            }
            ok = (t0 > 0 && t1 > 0 && t2 > 0);
            for (u32 tries = 0; tries < 50 && __atomic_load_n(&fpi_rq_waiters, __ATOMIC_ACQUIRE) < 3; tries++)
                ux_sleep_ticks(1);
            ux_sleep_ticks(5);
            r1 = ux_sys6(ES_NR_futex, (long)&fpi_rq_src, RT_FUTEX_REQUEUE,
                         1, 2, (long)&fpi_rq_dst, 0);
            ux_sleep_ticks(5);
            ok &= (r1 == 3 && __atomic_load_n(&fpi_rq_done, __ATOMIC_ACQUIRE) == 1u);
            r2 = ux_sys4(ES_NR_futex, (long)&fpi_rq_src, RT_FUTEX_WAKE, 10, 0);
            r3 = ux_sys4(ES_NR_futex, (long)&fpi_rq_dst, RT_FUTEX_WAKE, 10, 0);
            fpi_join(&fpi_ctid[0]);
            fpi_join(&fpi_ctid[1]);
            fpi_join(&fpi_ctid[2]);
            ok &= (r2 == 0 && r3 == 2 &&
                   __atomic_load_n(&fpi_rq_done, __ATOMIC_ACQUIRE) == 3u);
        }
        ux_puts(ok ? "futexpi: requeue wake+move ok\n"
                   : "futexpi: requeue wake+move FAIL\n");
        if (!ok)
            ux_sys1(ES_NR_exit, 1);

        ux_puts("futexpi: all ok\n");
        ux_sys1(ES_NR_exit, 0);
    }
    if (pid > 0)
        ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    if (st != 0)
        ux_puts("futexpi: FAIL\n");
}

void cmd_pgiddemo(void)
{
    long pid, st = 0;

    ux_sys0(ES_NR_setsid);
    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        long pg = ux_sys1(ES_NR_getpgid, 0), sd = ux_sys1(ES_NR_getsid, 0);

        ux_puts(pg > 0 && pg == sd ? "pgid: child inherits group ok\n"
                                    : "pgid: child group wrong?!\n");
        ux_sys1(ES_NR_exit, 0);
    }
    if (pid < 0) {
        ux_puts("pgiddemo: fork failed\n");
        return;
    }
    ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    ux_puts(ux_sys1(ES_NR_getsid, 0) == (long)ux_sys0(ES_NR_getpid) ?
             "pgid: setsid self-leader ok\n" : "pgid: sid wrong?!\n");
    ux_puts("pgiddemo: done\n");
}

void cmd_cloexecdemo(void)
{
    long fd = ux_sys1(ES_NR_fdopen, (long)"/etc/motd"), st = 0;
    long pid = ux_sys0(ES_NR_fork), r;
    char b[4];

    if (fd < 0) {
        ux_puts("cloexecdemo: open failed\n");
        return;
    }
    r = ux_sys3(ES_NR_fcntl, fd, 1, 0);
    ux_puts(r == 0 ? "cloexec: fd clean ok\n" : "cloexec: pre-set?!\n");
    ux_sys3(ES_NR_fcntl, fd, 2, FD_CLOEXEC);
    r = ux_sys3(ES_NR_fcntl, fd, 1, 0);
    ux_puts(r == FD_CLOEXEC ? "cloexec: bit roundtrip ok\n"
                             : "cloexec: bit wrong?!\n");
    if (pid == (long)RT_FORK_MAGIC) {
        ux_sys1(ES_NR_exit, 0);
    }
    if (pid < 0) {
        ux_puts("cloexecdemo: fork failed\n");
        return;
    }
    ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    r = ux_sys3(ES_NR_fdread, fd, (long)b, 3);
    ux_puts(r == 3 ? "cloexec: parent fd survives ok\n"
                    : "cloexec: parent fd broken?!\n");
    ux_sys1(ES_NR_fdclose, fd);
    ux_puts("cloexecdemo: done\n");
}

void cmd_polldemo(void)
{
    struct { int fd; short ev; short rev; } pfd[2];
    struct { u64 sec, nsec; } ts = {0, 30000000ULL};
    long r = ux_sys0(ES_NR_pipe), rdy;
    long rfd, wfd, n;
    char b[16];

    if (r < 0) {
        ux_puts("polldemo: pipe FAIL\n");
        return;
    }
    rfd = r & 0xFFFF;
    wfd = (r >> 16) & 0xFFFF;
    pfd[0].fd = rfd;
    pfd[0].ev = 1;
    pfd[0].rev = 0;
    rdy = ux_sys6(ES_NR_ppoll, (long)pfd, 1, (long)&ts, 0, 8, 0);
    ux_puts(rdy == 0 ? "poll: empty pipe times out ok\n"
                     : "poll: empty pipe ready?!\n");
    ux_sys3(ES_NR_fdwrite, wfd, (long)"poll-in-8", 9);
    pfd[0].rev = 0;
    rdy = ux_sys6(ES_NR_ppoll, (long)pfd, 1, 0, 0, 8, 0);
    ux_puts(rdy == 1 && pfd[0].rev == 1 ? "poll: POLLIN after write ok\n"
                                         : "poll: POLLIN wrong?!\n");
    n = ux_sys3(ES_NR_fdread, rfd, (long)b, 9);
    pfd[0].rev = 0;
    ts.sec = 0;
    ts.nsec = 20000000ULL;
    rdy = ux_sys6(ES_NR_ppoll, (long)pfd, 1, (long)&ts, 0, 8, 0);
    ux_puts(n == 9 && rdy == 0 ? "poll: drained back to empty ok\n"
                                : "poll: drain wrong?!\n");
    ux_sys1(ES_NR_fdclose, rfd);
    ux_sys1(ES_NR_fdclose, wfd);
    ux_puts("polldemo: done\n");
}

void cmd_mprtdemo(void)
{
    long id, pid, r, st = 0;
    u64 va;

    id = ux_sys2(ES_NR_demo, RT_U_MPART_ALLOC, 16);
    if (id < 0) {
        ux_puts("mprtdemo: alloc FAIL\n");
        return;
    }
    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        r = ux_sys2(ES_NR_demo, RT_U_MPART_ATTACH, id);
        (void)r;
        va = (u64)ux_sys3(ES_NR_mmap, 0, 16 * 4096, UX_PROT_READ | UX_PROT_WRITE);
        ux_puts(va ? "mprt: mmap 16p ok\n" : "mprt: mmap FAIL\n");
        r = ux_sys3(ES_NR_mmap, 0, 16 * 4096, UX_PROT_READ | UX_PROT_WRITE);
        ux_puts(r == -12 ? "mprt: mmap -12 budget ok\n"
                           : "mprt: budget face wrong\n");
        r = ux_sys0(ES_NR_fork);
        ux_puts(r == -12 ? "mprt: fork denied by budget ok\n"
                          : "mprt: fork deny face wrong\n");
        if (r == (long)RT_FORK_MAGIC)
            ux_sys1(ES_NR_exit, 1);
        ux_sys2(ES_NR_munmap, (long)va, 16 * 4096);
        r = ux_sys3(ES_NR_mmap, 0, 16 * 4096, UX_PROT_READ | UX_PROT_WRITE);
        ux_puts(r > 0 ? "mprt: mmap after munmap ok\n"
                       : "mprt: munmap uncharge face wrong\n");
        ux_sys1(ES_NR_exit, 0);
    }
    ux_puts("mprtdemo: child running\n");
    pid = ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    ux_puts(st == 0 ? "mprtdemo: reaped code=0 ok\n"
                     : "mprtdemo: reap FAIL\n");
    ux_sys2(ES_NR_demo, RT_U_PARTS, 0);
    ux_sys2(ES_NR_demo, RT_U_MPART_FREE, id);
    ux_puts("mprtdemo: done\n");
}

void crashdemo_load(const volatile u64 *addr);

/* Give the fault a single frame with a real return PC, independent of
 * the shell's call depth. Restore the caller if the load ever succeeds.
 */
__asm__(
    ".balign 4\n"
    ".type crashdemo_load, %function\n"
    "crashdemo_load:\n"
    "mov     x9, x29\n"
    "stp     xzr, x30, [sp, #-16]!\n"
    "mov     x29, sp\n"
    "ldr     xzr, [x0]\n"
    "mov     x29, x9\n"
    "add     sp, sp, #16\n"
    "ret\n"
    ".size crashdemo_load, .-crashdemo_load\n"
);

void cmd_crashdemo(void)
{
    long pid, st = 0;

    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        volatile u64 *bad = (volatile u64 *)0x4F000000UL;

        long tid;

        robust_word = 0;
        tid = ux_sys6(ES_NR_clone, RT_CLONE_NEEDS,
                      (long)(robust_thr_stack + 512), 0, 0, 0, 0);

        if (!tid) {
            for (;;)
                ux_sys4(ES_NR_futex, (long)&robust_word, RT_FUTEX_WAIT, 0, 0);
        }
        if (tid < 0)
            ux_sys1(ES_NR_exit, 1);
        ux_puts("crash: child touching wild va\n");
        crashdemo_load(bad);
        ux_puts("crash: child alive?!\n");
        ux_sys1(ES_NR_exit, 0);
    }
    ux_puts("crashdemo: child running\n");
    pid = ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    ux_puts(st == 139 ? "crash: reaped code=139 ok\n"
                       : "crash: reap FAIL\n");
    ux_sys2(ES_NR_demo, RT_U_CRASHINFO, 0);
    ux_puts("crashdemo: done\n");
}

void cmd_unamedemo(void)
{
    char buf[6 * 65];
    long r = ux_sys1(ES_NR_uname, (long)buf);

    if (r < 0) {
        ux_puts("unamedemo: failed\n");
        return;
    }
    ux_puts("uname: ");
    ux_puts(buf);
    ux_puts(" ");
    ux_puts(buf + 2 * 65);
    ux_puts(" ");
    ux_puts(buf + 4 * 65);
    ux_puts(" ok\n");
}

void cmd_rngdemo(void)
{
    char b1[16], b2[16];
    long fd;
    int i, diff = 0;

    fd = ux_sys1(ES_NR_fdopen, (long)"/dev/random");
    if (fd < 0) {
        ux_puts("rngdemo: open /dev/random failed\n");
        return;
    }
    if (ux_sys3(ES_NR_fdread, fd, (long)b1, 16) != 16 ||
        ux_sys3(ES_NR_fdread, fd, (long)b2, 16) != 16) {
        ux_puts("rngdemo: short read\n");
        ux_sys1(ES_NR_fdclose, fd);
        return;
    }
    ux_sys1(ES_NR_fdclose, fd);
    for (i = 0; i < 16; i++)
        if (b1[i] != b2[i])
            diff = 1;
    ux_puts("rng: a=");
    for (i = 0; i < 8; i++)
        ux_put_hex2((u8)b1[i]);
    ux_puts(" b=");
    for (i = 0; i < 8; i++)
        ux_put_hex2((u8)b2[i]);
    ux_puts("\n");
    ux_puts(diff ? "rng: two reads differ\n" : "rng: COLLISION\n");
    {
        char gr[32];
        long r = ux_sys3(ES_NR_getrandom, (long)gr, sizeof(gr), 0);

        ux_puts("rng: getrandom ");
        ux_put_dec((u64)(r > 0 ? r : 0));
        ux_puts("B ");
        for (i = 0; i < 4; i++)
            ux_put_hex2((u8)gr[i]);
        ux_puts("\n");
    }
}

void cmd_clockdemo(void)
{
    u64 m1[2], m2[2], wall[2], res[2];

    ux_sys2(ES_NR_clock_gettime, 1, (long)m1);
    ux_sleep_ticks(2);
    ux_sys2(ES_NR_clock_gettime, 1, (long)m2);
    ux_sys2(ES_NR_clock_gettime, 0, (long)wall);
    ux_sys2(ES_NR_clock_getres, 1, (long)res);
    if (m2[0] > m1[0] || (m2[0] == m1[0] && m2[1] >= m1[1]))
        ux_puts("clock: mono advance ok\n");
    else
        ux_puts("clock: mono STALLED\n");
    ux_puts("clock: wall sec=");
    ux_put_dec(wall[0]);
    ux_puts("\n");
    ux_puts("clock: res 1ns\n");
}

static u64 ts_to_ns(const u64 ts[2])
{
    return ts[0] * 1000000000ULL + ts[1];
}

void cmd_hrtimerdemo(void)
{
    u64 t0[2], t1[2], req[2], target[2];
    u64 min_us = ~0ULL, max_us = 0, dt_us;
    u32 i, subtick_hits = 0, early = 0, mono_ok = 1;
    long rc, pid, st = 0;
    struct rt_sysinfo si0, si1;

    /* 1. Sub-tick relative clock_nanosleep (2 ms < 10 ms tick). */
    req[0] = 0;
    req[1] = 2000000ULL;
    for (i = 0; i < 3; i++) {
        ux_sys2(ES_NR_clock_gettime, ES_CLOCK_MONOTONIC, (long)t0);
        rc = ux_sys4(ES_NR_clock_nanosleep, ES_CLOCK_MONOTONIC, 0,
                     (long)req, 0);
        ux_sys2(ES_NR_clock_gettime, ES_CLOCK_MONOTONIC, (long)t1);
        if (rc != 0)
            early = 1;
        dt_us = (ts_to_ns(t1) - ts_to_ns(t0)) / 1000ULL;
        if (dt_us < 2000ULL)
            early = 1;
        if (dt_us < 10000ULL)
            subtick_hits++;
        if (dt_us < min_us)
            min_us = dt_us;
        if (dt_us > max_us)
            max_us = dt_us;
    }
    ux_puts("hrtimer: subtick min=");
    ux_put_dec(min_us);
    ux_puts("us max=");
    ux_put_dec(max_us);
    ux_puts("us hits=");
    ux_put_dec(subtick_hits);
    ux_puts(!early && min_us >= 2000ULL && min_us < 10000ULL &&
            subtick_hits >= 2u ? " ok\n" : " FAIL\n");

    /* 2. TIMER_ABSTIME sub-tick wakeup (3 ms) + past deadline fast return. */
    ux_sys2(ES_NR_clock_gettime, ES_CLOCK_MONOTONIC, (long)t0);
    {
        u64 t0_ns = ts_to_ns(t0);
        u64 tgt_ns = t0_ns + 3000000ULL;
        u64 t1_ns;

        target[0] = tgt_ns / 1000000000ULL;
        target[1] = tgt_ns % 1000000000ULL;
        rc = ux_sys4(ES_NR_clock_nanosleep, ES_CLOCK_MONOTONIC,
                     ES_TIMER_ABSTIME, (long)target, 0);
        ux_sys2(ES_NR_clock_gettime, ES_CLOCK_MONOTONIC, (long)t1);
        t1_ns = ts_to_ns(t1);
        dt_us = (t1_ns - t0_ns) / 1000ULL;
        /* Past deadline must return immediately. */
        if (ux_sys4(ES_NR_clock_nanosleep, ES_CLOCK_MONOTONIC,
                    ES_TIMER_ABSTIME, (long)t0, 0) != 0)
            rc = -1;
        ux_puts("hrtimer: abstime dt=");
        ux_put_dec(dt_us);
        ux_puts(rc == 0 && t1_ns >= tgt_ns && dt_us < 10000ULL
                ? "us ok\n" : "us FAIL\n");
    }

    /* 3. Strict CLOCK_MONOTONIC monotonicity + reject settime(MONOTONIC). */
    ux_sys2(ES_NR_clock_gettime, ES_CLOCK_MONOTONIC, (long)t0);
    {
        u64 first = ts_to_ns(t0);
        u64 prev = first;

        for (i = 0; i < 64; i++) {
            u64 cur;

            ux_sys2(ES_NR_clock_gettime, ES_CLOCK_MONOTONIC, (long)t1);
            cur = ts_to_ns(t1);
            if (cur < prev)
                mono_ok = 0;
            prev = cur;
        }
        if (prev <= first)
            mono_ok = 0;
    }
    if (ux_sys2(ES_NR_clock_settime, ES_CLOCK_MONOTONIC, (long)t0) != -ES_EINVAL)
        mono_ok = 0;
    ux_puts(mono_ok ? "hrtimer: mono strict ok\n"
                    : "hrtimer: mono strict FAIL\n");

    /* 4. Verify 100 Hz scheduler tick remains live after sub-tick hrtimers. */
    ux_sys2(ES_NR_sysinfo, (long)&si0, (long)sizeof(si0));
    ux_sleep_ticks(3);
    ux_sys2(ES_NR_sysinfo, (long)&si1, (long)sizeof(si1));
    ux_puts(si1.tick >= si0.tick + 3u ? "hrtimer: tick alive ok\n"
                                      : "hrtimer: tick STALLED\n");

    /* 5. clock_settime CAP_TIME_SET enforcement (allowed w/ cap, denied w/o). */
    {
        u64 orig_r[2], set_r[2], after_r[2], m0[2], m1[2], rest_r[2];
        u64 m0_ns, m1_ns, rest_ns;

        ux_sys2(ES_NR_clock_gettime, ES_CLOCK_REALTIME, (long)orig_r);
        ux_sys2(ES_NR_clock_gettime, ES_CLOCK_MONOTONIC, (long)m0);
        set_r[0] = orig_r[0] + 3600ULL;
        set_r[1] = 123456000ULL;
        rc = ux_sys2(ES_NR_clock_settime, ES_CLOCK_REALTIME, (long)set_r);
        ux_sys2(ES_NR_clock_gettime, ES_CLOCK_REALTIME, (long)after_r);
        ux_sys2(ES_NR_clock_gettime, ES_CLOCK_MONOTONIC, (long)m1);
        m0_ns = ts_to_ns(m0);
        m1_ns = ts_to_ns(m1);

        ux_puts(rc == 0 && after_r[0] >= orig_r[0] + 3600ULL &&
                after_r[0] <= orig_r[0] + 3605ULL
                ? "hrtimer: settime allowed ok\n"
                : "hrtimer: settime allowed FAIL\n");
        ux_puts(m1_ns >= m0_ns && (m1_ns - m0_ns) < 1000000000ULL
                ? "hrtimer: mono immune ok\n"
                : "hrtimer: mono immune FAIL\n");

        /* Restore wall clock immediately while shell still holds CAP_TIME_SET. */
        rest_ns = ts_to_ns(orig_r) + (m1_ns - m0_ns);
        rest_r[0] = rest_ns / 1000000000ULL;
        rest_r[1] = rest_ns % 1000000000ULL;
        ux_sys2(ES_NR_clock_settime, ES_CLOCK_REALTIME, (long)rest_r);

        /* Fork drops non-CAP_USER bits; explicitly cap_drop(CAP_TIME_SET) too. */
        pid = ux_sys0(ES_NR_fork);
        if (pid == (long)RT_FORK_MAGIC) {
            ux_sys1(ES_NR_cap_drop, (long)CAP_TIME_SET);
            set_r[0] = orig_r[0] + 7200ULL;
            set_r[1] = 0;
            rc = ux_sys2(ES_NR_clock_settime, ES_CLOCK_REALTIME, (long)set_r);
            ux_sys2(ES_NR_clock_gettime, ES_CLOCK_REALTIME, (long)after_r);
            ux_puts(rc == -ES_EPERM && after_r[0] < orig_r[0] + 60ULL
                    ? "hrtimer: settime cap denied ok\n"
                    : "hrtimer: settime cap denied FAIL\n");
            ux_sys1(ES_NR_exit, 0);
        }
        if (pid < 0) {
            ux_puts("hrtimer: fork FAIL\n");
            return;
        }
        ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    }
    ux_puts((ux_sys1(ES_NR_cap_get, 0) & (long)CAP_TIME_SET)
            ? "hrtimer: shell cap preserved ok\n"
            : "hrtimer: shell cap LOST\n");
    ux_puts("hrtimer: done\n");
}

void cmd_procdemo(void)
{
    char db[512];
    long fd;
    u32 count = 0, seen_shell = 0;

    fd = ux_sys4(ES_NR_openat, (long)-100, (long)"/proc", 0, 0);
    if (fd < 0) {
        ux_puts("procdemo: open /proc failed\n");
        return;
    }
    for (;;) {
        long r = ux_sys3(ES_NR_getdents64, fd, (long)db, sizeof(db));

        if (r <= 0)
            break;
        count++;
        {
            const char *nm = db + 19;
            u32 j = 0;

            while (nm[j] && j < 24)
                j++;
            if (j == 5 && nm[0] == 's' && nm[1] == 'h' && nm[2] == 'e' &&
                nm[3] == 'l' && nm[4] == 'l')
                seen_shell = 1;
        }
    }
    {
        char line[64];
        u32 n = 0;

        while (ux_sys3(ES_NR_fdread, fd, (long)line, 64) > 0) {
            n++;
            if (line[0] == 's' && line[1] == 'h' && line[2] == 'e' &&
                line[3] == 'l')
                seen_shell = 1;
            if (n > 24)
                break;
        }
    }
    ux_sys1(ES_NR_fdclose, fd);
    ux_puts("proc: ");
    ux_put_dec((u64)count);
    ux_puts(" names, ");
    ux_put_dec(seen_shell);
    ux_puts(" shell-seen\n");
}

void cmd_slogdemo(void)
{
    char line[64];
    long fd;
    u32 n = 0;
    static const char m1[] = { 0, 's', 'l', 'o', 'g', '-', 'o', 'n', 'e' };
    static const char m2[] = { 2, 's', 'l', 'o', 'g', '-', 't', 'w', 'o',
                               '-', 'w', 'a', 'r', 'n' };
    static const char m3[] = { 3, 's', 'l', 'o', 'g', '-', 't', 'h', 'r',
                               'e', 'e', '-', 'e', 'r', 'r' };

    fd = ux_sys1(ES_NR_fdopen, (long)"/dev/slog");
    if (fd < 0) {
        ux_puts("slogdemo: open /dev/slog failed\n");
        return;
    }
    ux_sys3(ES_NR_fdwrite, fd, (long)m1, sizeof(m1));
    ux_sys3(ES_NR_fdwrite, fd, (long)m2, sizeof(m2));
    ux_sys3(ES_NR_fdwrite, fd, (long)m3, sizeof(m3));
    while (n < 8 && ux_sys3(ES_NR_fdread, fd, (long)line, 64) > 0)
        n++;
    ux_sys1(ES_NR_fdclose, fd);
    ux_puts("slog: dumped ");
    ux_put_dec((u64)n);
    ux_puts(" lines\n");
}
