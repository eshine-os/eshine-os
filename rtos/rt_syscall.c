/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "sys_internal.h"

int sys_access_ok(const void *p, u64 len)
{
    static const u64 starts[] = {0x40200000UL, 0x40C00000UL, 0x41000000UL};
    u64 a = (u64)p;

    for (u32 i = 0; i < sizeof(starts) / sizeof(starts[0]); i++) {
        u64 end = starts[i] + 0x200000UL;

        if (a >= starts[i] && a < end && len <= end - a)
            return 1;
    }
    return 0;
}

int sys_copy_from_user_checked(void *dst, const void *src, u64 len)
{
    if (!sys_access_ok(src, len))
        return -ES_EFAULT;
    return rt_copy_from_user(dst, src, len);
}

int sys_copy_to_user_checked(void *dst, const void *src, u64 len)
{
    if (!sys_access_ok(dst, len))
        return -ES_EFAULT;
    return rt_copy_to_user(dst, src, len);
}

int rt_get_user_u32(u32 *dst, const void *src)
{
    if (((u64)src & (sizeof(*dst) - 1)) || !sys_access_ok(src, sizeof(*dst)))
        return -ES_EFAULT;
    return rt_load_user_u32(dst, src);
}

int rt_put_user_u32(void *dst, u32 val)
{
    if (((u64)dst & (sizeof(val) - 1)) || !sys_access_ok(dst, sizeof(val)))
        return -ES_EFAULT;
    return rt_store_user_u32(dst, val);
}

typedef long (*rt_sysfn_t)(u64 *frame);

static long sys_ni(u64 *frame)
{
    (void)frame;
    return -ES_ENOSYS;
}

static rt_sysfn_t table[ES_NR_MAX];

void rt_syscall_init(void)
{
    rt_task_pool_init();
    for (u32 i = 0; i < ES_NR_MAX; i++)
        table[i] = sys_ni;
    table[ES_NR_read]    = sys_read;
    table[ES_NR_write]   = sys_write;
    table[ES_NR_getpid]  = sys_getpid;
    table[ES_NR_sysinfo] = sys_sysinfo;
    table[ES_NR_hvc]     = sys_hvc;
    table[ES_NR_demo]    = sys_demo;
    table[ES_NR_exit]       = sys_exit;
    table[ES_NR_mmap]       = sys_mmap;
    table[ES_NR_munmap]     = sys_munmap;
    table[ES_NR_MPROTECT]   = sys_mprotect;
    table[ES_NR_wait4]      = sys_wait4;
    table[ES_NR_fork]       = sys_fork;
    table[ES_NR_exec_setup] = sys_exec_setup;
    table[ES_NR_ch_create]   = sys_ch_create;
    table[ES_NR_ch_destroy]  = sys_ch_destroy;
    table[ES_NR_name_attach] = sys_name_attach;
    table[ES_NR_name_detach] = sys_name_detach;
    table[ES_NR_name_open]   = sys_name_open;
    table[ES_NR_conn_detach] = sys_conn_detach;
    table[ES_NR_msg_send]    = sys_msg_send;
    table[ES_NR_msg_recv]    = sys_msg_recv;
    table[ES_NR_msg_reply]   = sys_msg_reply;
    table[ES_NR_msg_pulse]   = sys_msg_pulse;
    table[ES_NR_fdopen]      = sys_fdopen;
    table[ES_NR_fdclose]     = sys_fdclose;
    table[ES_NR_fdread]      = sys_fdread;
    table[ES_NR_fdwrite]     = sys_fdwrite;
    table[ES_NR_shm_create]  = sys_shm_create;
    table[ES_NR_shm_attach]  = sys_shm_attach;
    table[ES_NR_shm_detach]  = sys_shm_detach;
    table[ES_NR_shm_destroy] = sys_shm_destroy;
    table[ES_NR_mq_open]     = sys_mq_open;
    table[ES_NR_mq_send]     = sys_mq_send;
    table[ES_NR_mq_receive]  = sys_mq_receive;
    table[ES_NR_mq_close]    = sys_mq_close;
    table[ES_NR_mq_unlink]   = sys_mq_unlink;
    table[ES_NR_msg_read]    = sys_msg_read;
    table[ES_NR_pipe]        = sys_pipe;
    table[ES_NR_fdcreate]    = sys_fdcreate;
    table[ES_NR_fdunlink]    = sys_fdunlink;
    table[ES_NR_fddir]       = sys_fddir;
    table[ES_NR_futex]        = sys_futex;
    table[ES_NR_kill]         = sys_kill;
    table[ES_NR_rt_sigaction] = sys_sigaction;
    table[ES_NR_rt_sigreturn] = sys_rt_sigreturn;
    table[ES_NR_rt_sigtimedwait] = sys_sigtimedwait;
    table[ES_NR_rt_sigqueueinfo] = sys_sigqueueinfo;
    table[ES_NR_readv]           = sys_readv;
    table[ES_NR_writev]          = sys_writev;
    table[ES_NR_ioctl]           = sys_ioctl;
    table[ES_NR_exit_group]      = sys_exit;
    table[ES_NR_set_tid_address] = sys_set_tid_address;
    table[ES_NR_rt_sigprocmask]  = sys_rt_sigprocmask;
    table[ES_NR_lseek]           = sys_lseek;
    table[ES_NR_gettid]          = sys_gettid;
    table[ES_NR_clone]           = sys_clone;
    table[ES_NR_dup3]            = sys_dup3;
    table[ES_NR_fcntl]           = sys_fcntl;
    table[ES_NR_openat]          = sys_openat;
    table[ES_NR_close]           = sys_close;
    table[ES_NR_getdents64]      = sys_getdents64;
    table[ES_NR_newfstatat]      = sys_newfstatat;
    table[ES_NR_setuid]          = sys_uid0;
    table[ES_NR_setgid]          = sys_uid0;
    table[ES_NR_clock_settime]   = sys_clock_settime;
    table[ES_NR_clock_gettime]   = sys_clock_gettime;
    table[ES_NR_nanosleep]       = sys_nanosleep;
    table[ES_NR_clock_getres]    = sys_clock_getres;
    table[ES_NR_clock_nanosleep] = sys_clock_nanosleep;
    table[ES_NR_gettimeofday]    = sys_gettimeofday;
    table[ES_NR_getuid]          = sys_uid0;
    table[ES_NR_geteuid]         = sys_uid0;
    table[ES_NR_getgid]          = sys_uid0;
    table[ES_NR_getegid]         = sys_uid0;
    table[ES_NR_brk]             = sys_brk;
    table[ES_NR_getrandom]       = sys_getrandom;
    table[ES_NR_ppoll]           = sys_ppoll;
    table[ES_NR_cap_drop]        = sys_cap_drop;
    table[ES_NR_cap_get]         = sys_cap_get;
    table[ES_NR_uuid_get]        = sys_uuid_get;
    table[ES_NR_rlimit_self]     = sys_rlimit_self;
    table[ES_NR_sched_setparam]  = sys_sched_setparam;
    table[ES_NR_sched_setscheduler] = sys_sched_setscheduler;
    table[ES_NR_sched_getscheduler] = sys_sched_getscheduler;
    table[ES_NR_sched_getparam]  = sys_sched_getparam;
    table[ES_NR_sched_setaffinity] = sys_sched_setaffinity;
    table[ES_NR_sched_getaffinity] = sys_sched_getaffinity;
    table[ES_NR_sched_yield]      = sys_sched_yield;
    table[ES_NR_sched_get_priority_max] = sys_sched_get_priority_max;
    table[ES_NR_sched_get_priority_min] = sys_sched_get_priority_min;
    table[ES_NR_sched_rr_get_interval] = sys_sched_rr_get_interval;
    table[ES_NR_getcpu]          = sys_getcpu;
    table[ES_NR_setpriority]     = sys_setpriority;
    table[ES_NR_getpriority]     = sys_getpriority;
    table[ES_NR_rt_sigpending]   = sys_rt_sigpending;
    table[ES_NR_rt_sigsuspend]   = sys_rt_sigsuspend;
    table[ES_NR_sigaltstack]     = sys_sigaltstack;
    table[ES_NR_setsid]          = sys_setsid;
    table[ES_NR_getsid]          = sys_getsid;
    table[ES_NR_setpgid]         = sys_setpgid;
    table[ES_NR_getpgid]         = sys_getpgid;
    table[ES_NR_set_robust_list] = sys_set_robust_list;
    table[ES_NR_get_robust_list] = sys_get_robust_list;
    table[ES_NR_uname]           = sys_uname;
    table[ES_NR_timer_create]    = sys_timer_create;
    table[ES_NR_timer_gettime]   = sys_timer_gettime;
    table[ES_NR_timer_getoverrun] = sys_timer_getoverrun;
    table[ES_NR_timer_settime]   = sys_timer_settime;
    table[ES_NR_timer_delete]    = sys_timer_delete;
    table[ES_NR_getitimer]       = sys_getitimer;
    table[ES_NR_setitimer]       = sys_setitimer;
    table[ES_NR_socket]          = sys_socket;
    table[ES_NR_bind]            = sys_bind;
    table[ES_NR_listen]          = sys_listen;
    table[ES_NR_accept]          = sys_accept;
    table[ES_NR_connect]          = sys_connect;
    table[ES_NR_sendto]          = sys_sendto;
    table[ES_NR_recvfrom]        = sys_recvfrom;
    table[ES_NR_shutdown]        = sys_shutdown;
}

void rt_syscall_dispatch(u64 *frame)
{
    rt_crash_snapshot(rt_cur, frame);
    u64 nr = FR(8);
    long r = (nr < ES_NR_MAX) ? (long)table[nr](frame)
                              : -(long)ES_ENOSYS;

    if (r == ES_ERESTARTSYS) {
        /*
         * SA_RESTART: rewind ELR to the SVC and preserve x0 so sigreturn
         * retries the call with its original arguments. Without SA_RESTART
         * the interrupted call fails with -EINTR instead.
         */
        if (rt_sig_restartable())
            frame[0] -= 4;
        else
            FR(0) = -(long)ES_EINTR;
    } else {
        FR(0) = (u64)r;
    }
    {
        int term = rt_sig_deliver(frame);

        if (term) {
            rt_crash_record(rt_cur->proc, frame, 0, 0, 0,
                            (u32)term);
            frame[2] = (u64)(long)term;
            sys_exit(frame);
            __builtin_unreachable();
        }
    }
}

void rt_el0_fault(u64 *frame)
{
    u64 esr, far;

    __asm__ volatile("mrs %0, esr_el1" : "=r"(esr));
    __asm__ volatile("mrs %0, far_el1" : "=r"(far));
    if ((esr >> 26) == 0x07) {
        rt_fp_trap_cur();
        return;
    }
    /*
     * Retry translation faults after mapping the page. Permission faults
     * remain fatal.
     */
    {
        u32 fsc = (u32)(esr & 0x3Fu);

        if (fsc >= 0x04 && fsc <= 0x07 && rt_pfault(far, esr) == 0)
            return;
    }
    if (rt_cur->proc)
        rt_puts_u64("EL0 fault: pid=", (u64)rt_cur->proc->pid, "\n");
    rt_puts_hex("EL0 fault: esr=0x", esr, "\n");
    rt_puts_hex("EL0 fault: elr=0x", frame[0], "\n");
    rt_puts_hex("EL0 fault: far=0x", far, "\n");
    rt_crash_record(rt_cur->proc, frame, esr, frame[0], far, 139u);
    frame[2] = 139;
    sys_exit(frame);
    __builtin_unreachable();
}
