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

static const rt_sysfn_t table[ES_NR_MAX] = {
    [ES_NR_read] = sys_read,
    [ES_NR_write] = sys_write,
    [ES_NR_getpid] = sys_getpid,
    [ES_NR_sysinfo] = sys_sysinfo,
    [ES_NR_hvc] = sys_hvc,
    [ES_NR_demo] = sys_demo,
    [ES_NR_exit] = sys_exit,
    [ES_NR_mmap] = sys_mmap,
    [ES_NR_munmap] = sys_munmap,
    [ES_NR_MPROTECT] = sys_mprotect,
    [ES_NR_wait4] = sys_wait4,
    [ES_NR_fork] = sys_fork,
    [ES_NR_console_fork] = sys_fork,
    [ES_NR_admin_request] = sys_admin_request,
    [ES_NR_execve] = sys_execve,
    [ES_NR_exec_setup] = sys_exec_setup,
    [ES_NR_ch_create] = sys_ch_create,
    [ES_NR_ch_destroy] = sys_ch_destroy,
    [ES_NR_name_attach] = sys_name_attach,
    [ES_NR_name_detach] = sys_name_detach,
    [ES_NR_name_open] = sys_name_open,
    [ES_NR_conn_detach] = sys_conn_detach,
    [ES_NR_msg_send] = sys_msg_send,
    [ES_NR_msg_recv] = sys_msg_recv,
    [ES_NR_msg_reply] = sys_msg_reply,
    [ES_NR_msg_pulse] = sys_msg_pulse,
    [ES_NR_fdopen] = sys_fdopen,
    [ES_NR_fdclose] = sys_fdclose,
    [ES_NR_fdread] = sys_fdread,
    [ES_NR_fdwrite] = sys_fdwrite,
    [ES_NR_shm_create] = sys_shm_create,
    [ES_NR_shm_attach] = sys_shm_attach,
    [ES_NR_shm_detach] = sys_shm_detach,
    [ES_NR_shm_destroy] = sys_shm_destroy,
    [ES_NR_mq_open] = sys_mq_open,
    [ES_NR_mq_send] = sys_mq_send,
    [ES_NR_mq_receive] = sys_mq_receive,
    [ES_NR_mq_close] = sys_mq_close,
    [ES_NR_mq_unlink] = sys_mq_unlink,
    [ES_NR_msg_read] = sys_msg_read,
    [ES_NR_pipe] = sys_pipe,
    [ES_NR_fdcreate] = sys_fdcreate,
    [ES_NR_fdunlink] = sys_fdunlink,
    [ES_NR_fddir] = sys_fddir,
    [ES_NR_futex] = sys_futex,
    [ES_NR_kill] = sys_kill,
    [ES_NR_rt_sigaction] = sys_sigaction,
    [ES_NR_rt_sigreturn] = sys_rt_sigreturn,
    [ES_NR_rt_sigtimedwait] = sys_sigtimedwait,
    [ES_NR_rt_sigqueueinfo] = sys_sigqueueinfo,
    [ES_NR_readv] = sys_readv,
    [ES_NR_writev] = sys_writev,
    [ES_NR_ioctl] = sys_ioctl,
    [ES_NR_exit_group] = sys_exit_group,
    [ES_NR_set_tid_address] = sys_set_tid_address,
    [ES_NR_rt_sigprocmask] = sys_rt_sigprocmask,
    [ES_NR_lseek] = sys_lseek,
    [ES_NR_gettid] = sys_gettid,
    [ES_NR_clone] = sys_clone,
    [ES_NR_getcwd] = sys_getcwd,
    [ES_NR_dup] = sys_dup,
    [ES_NR_dup3] = sys_dup3,
    [ES_NR_fcntl] = sys_fcntl,
    [ES_NR_mkdirat] = sys_mkdirat,
    [ES_NR_unlinkat] = sys_unlinkat,
    [ES_NR_renameat] = sys_renameat,
    [ES_NR_ftruncate] = sys_ftruncate,
    [ES_NR_faccessat] = sys_faccessat,
    [ES_NR_chdir] = sys_chdir,
    [ES_NR_fchdir] = sys_fchdir,
    [ES_NR_fchmodat] = sys_fchmodat,
    [ES_NR_openat] = sys_openat,
    [ES_NR_close] = sys_close,
    [ES_NR_pipe2] = sys_pipe2,
    [ES_NR_getdents64] = sys_getdents64,
    [ES_NR_newfstatat] = sys_newfstatat,
    [ES_NR_fstat] = sys_fstat,
    [ES_NR_sync] = sys_sync,
    [ES_NR_utimensat] = sys_utimensat,
    [ES_NR_umask] = sys_umask,
    [ES_NR_renameat2] = sys_renameat2,
    [ES_NR_faccessat2] = sys_faccessat2,
    [ES_NR_setuid] = sys_uid0,
    [ES_NR_setgid] = sys_uid0,
    [ES_NR_clock_settime] = sys_clock_settime,
    [ES_NR_clock_gettime] = sys_clock_gettime,
    [ES_NR_nanosleep] = sys_nanosleep,
    [ES_NR_clock_getres] = sys_clock_getres,
    [ES_NR_clock_nanosleep] = sys_clock_nanosleep,
    [ES_NR_gettimeofday] = sys_gettimeofday,
    [ES_NR_getuid] = sys_uid0,
    [ES_NR_geteuid] = sys_uid0,
    [ES_NR_getgid] = sys_uid0,
    [ES_NR_getegid] = sys_uid0,
    [ES_NR_brk] = sys_brk,
    [ES_NR_getrandom] = sys_getrandom,
    [ES_NR_ppoll] = sys_ppoll,
    [ES_NR_cap_drop] = sys_cap_drop,
    [ES_NR_cap_get] = sys_cap_get,
    [ES_NR_uuid_get] = sys_uuid_get,
    [ES_NR_rlimit_self] = sys_rlimit_self,
    [ES_NR_sched_setparam] = sys_sched_setparam,
    [ES_NR_sched_setscheduler] = sys_sched_setscheduler,
    [ES_NR_sched_getscheduler] = sys_sched_getscheduler,
    [ES_NR_sched_getparam] = sys_sched_getparam,
    [ES_NR_sched_setaffinity] = sys_sched_setaffinity,
    [ES_NR_sched_getaffinity] = sys_sched_getaffinity,
    [ES_NR_sched_yield] = sys_sched_yield,
    [ES_NR_sched_get_priority_max] = sys_sched_get_priority_max,
    [ES_NR_sched_get_priority_min] = sys_sched_get_priority_min,
    [ES_NR_sched_rr_get_interval] = sys_sched_rr_get_interval,
    [ES_NR_getcpu] = sys_getcpu,
    [ES_NR_setpriority] = sys_setpriority,
    [ES_NR_getpriority] = sys_getpriority,
    [ES_NR_rt_sigpending] = sys_rt_sigpending,
    [ES_NR_rt_sigsuspend] = sys_rt_sigsuspend,
    [ES_NR_sigaltstack] = sys_sigaltstack,
    [ES_NR_setsid] = sys_setsid,
    [ES_NR_getsid] = sys_getsid,
    [ES_NR_setpgid] = sys_setpgid,
    [ES_NR_getpgid] = sys_getpgid,
    [ES_NR_set_robust_list] = sys_set_robust_list,
    [ES_NR_get_robust_list] = sys_get_robust_list,
    [ES_NR_uname] = sys_uname,
    [ES_NR_timer_create] = sys_timer_create,
    [ES_NR_timer_gettime] = sys_timer_gettime,
    [ES_NR_timer_getoverrun] = sys_timer_getoverrun,
    [ES_NR_timer_settime] = sys_timer_settime,
    [ES_NR_timer_delete] = sys_timer_delete,
    [ES_NR_getitimer] = sys_getitimer,
    [ES_NR_setitimer] = sys_setitimer,
    [ES_NR_socket] = sys_socket,
    [ES_NR_bind] = sys_bind,
    [ES_NR_listen] = sys_listen,
    [ES_NR_accept] = sys_accept,
    [ES_NR_connect] = sys_connect,
    [ES_NR_sendto] = sys_sendto,
    [ES_NR_recvfrom] = sys_recvfrom,
    [ES_NR_shutdown] = sys_shutdown,
};

bool sys_console_program(void)
{
    struct rt_proc *p = rt_cur->proc;

    return p && !p->console_shell && !p->console_root && p->leader == rt_cur &&
           (p->clone_child || p->loaded_program);
}

void sys_console_input(u64 *frame, int ch)
{
    if (sys_console_program() &&
        __atomic_load_n(&rt_cur->proc->console_waited, __ATOMIC_ACQUIRE) &&
        (ch == 3 || rt_take_ctrl_c())) {
        rt_puts("^C\n");
        FR(0) = 130;
        sys_exit_group(frame);
        __builtin_unreachable();
    }
}

void rt_syscall_dispatch(u64 *frame)
{
    rt_crash_snapshot(rt_cur, frame);
    u64 nr = FR(8);
    long r = nr < ES_NR_MAX && table[nr] ? table[nr](frame) : -ES_ENOSYS;

    /* Exit only from a syscall boundary, with handler resources released. */
    sys_console_check(frame);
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
}

/* Called with IRQs masked after EOI and after switching address spaces.
 * An EL0 register value is user input. EL1 stack/frame checks stay in vec.S. */
void rt_el0_return(u64 *frame)
{
    int term;

    if (!rt_cur->proc || (frame[1] & 0x1f))
        rt_panic_fault("invalid EL0 return mode or task");
    do {
        if (__atomic_load_n(&rt_cur->stop, __ATOMIC_ACQUIRE))
            rt_sched();
        rt_migrate_current();
    } while (__atomic_load_n(&rt_cur->target_cpu, __ATOMIC_ACQUIRE) != rt_cpu_id() ||
             __atomic_load_n(&rt_cur->stop, __ATOMIC_ACQUIRE));
    term = rt_sig_deliver(frame);
    if (!term && (frame[0] < 0x40000000UL || frame[0] >= 0x80000000UL ||
                  (frame[0] & 3) || rt_cur->usp < 0x40200000UL ||
                  rt_cur->usp >= 0x80000000UL))
        term = 139;
    if (term) {
        sys_mark_console_fault();
        rt_crash_record(rt_cur->proc, frame, 0, frame[0], 0, (u32)term);
        frame[2] = (u64)term;
        sys_exit_group(frame);
        __builtin_unreachable();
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

        if (((esr >> 26) == 0x20 || (esr >> 26) == 0x24) &&
            fsc >= 0x04 && fsc <= 0x07 && rt_pfault(far, esr) == 0)
            return;
    }
    if (rt_cur->proc)
        rt_puts_u64("EL0 fault: pid=", (u64)rt_cur->proc->pid, "\n");
    rt_puts_hex("EL0 fault: esr=0x", esr, "\n");
    rt_puts_hex("EL0 fault: elr=0x", frame[0], "\n");
    rt_puts_hex("EL0 fault: far=0x", far, "\n");
    rt_crash_record(rt_cur->proc, frame, esr, frame[0], far, 139u);
    sys_mark_console_fault();
    frame[2] = 139;
    sys_exit_group(frame);
    __builtin_unreachable();
}
