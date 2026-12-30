/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef SYS_INTERNAL_H
#define SYS_INTERNAL_H

/*
 * Private contract of the syscall modules (sys_proc, sys_mm, sys_ipc,
 * sys_fs, sys_time) and the dispatcher in rt_syscall.c. Not a public API.
 */
#include "rtos.h"

bool rt_admin_overflow_allowed(void);

#define RT_TICK_NS (1000000000ULL / RT_HZ)

static inline int sys_ts_to_ticks_ceil(const u64 ts[2], u64 *ticks)
{
    u64 fraction;

    if (ts[1] >= 1000000000ULL)
        return -ES_EINVAL;
    fraction = (ts[1] + RT_TICK_NS - 1) / RT_TICK_NS;
    if (ts[0] > (__INT64_MAX__ - fraction) / RT_HZ)
        return -ES_EINVAL;
    *ticks = ts[0] * RT_HZ + fraction;
    return 0;
}

/* The saved x0 occupies a padded slot. See the frame layout in vec.S. */
#define FR(i) (*(u64 *)((char *)frame + ((i) == 0 ? 16 : 24 + 8 * (i))))

#define ES_PROT_READ  1u
#define ES_PROT_WRITE 2u
#define ES_PROT_EXEC  4u
#define ES_NR_MPROTECT 226u
#define RT_U_SECPROBE 0x186u

extern int rt_load_user_u32(u32 *dst, const void *src);
extern int rt_store_user_u32(void *dst, u32 val);
extern int rt_load_user_u64(u64 *dst, const void *src);
extern u64 rt_as_mmap_prot(struct rt_proc *p, u64 hint, u64 len, u32 prot);
extern int rt_as_mprotect(struct rt_proc *p, u64 start, u64 len, u32 prot);
extern int rt_as_secprobe(struct rt_proc *p, u64 va, u32 prot);

/* Shared uaccess and path helpers. */
int sys_access_ok(const void *p, u64 len);
int sys_copy_from_user_checked(void *dst, const void *src, u64 len);
int sys_copy_to_user_checked(void *dst, const void *src, u64 len);
int sys_copy_in_str_strict(char *dst, u64 uptr, u32 max);
int sys_copy_in_str(char *dst, u64 uptr, u32 max);
void sys_kpath_norm(char *p);
int  sys_resolve_path(struct rt_proc *p, int dirfd, u64 upath, char *out,
                      u32 cap, bool allow_empty, bool *trailing_slash);
int sys_mmap_prot_ok(u64 prot);
void sys_ptimer_exit_all(struct rt_proc *p);

/* Syscall handlers in the read-only dispatch table. */
long sys_accept(u64 *frame);
long sys_bind(u64 *frame);
long sys_brk(u64 *frame);
long sys_cap_drop(u64 *frame);
long sys_cap_get(u64 *frame);
long sys_ch_create(u64 *frame);
long sys_ch_destroy(u64 *frame);
long sys_clock_getres(u64 *frame);
long sys_clock_gettime(u64 *frame);
long sys_clock_nanosleep(u64 *frame);
long sys_clock_settime(u64 *frame);
long sys_clone(u64 *frame);
long sys_close(u64 *frame);
long sys_conn_detach(u64 *frame);
long sys_connect(u64 *frame);
long sys_demo(u64 *frame);
long sys_dup3(u64 *frame);
long sys_execve(u64 *frame);
long sys_exec_setup(u64 *frame);
bool sys_console_program(void);
void sys_console_input(u64 *frame, int ch);
static inline void sys_console_check(u64 *frame)
{
    sys_console_input(frame, -1);
}
long sys_exit(u64 *frame);
long sys_exit_group(u64 *frame);

/* Keep explicit user exit codes distinct from fatal kernel outcomes. */
static inline void sys_mark_console_fault(void)
{
    struct rt_proc *p = rt_cur->proc;

    if (p && p->console_root)
        p->console_status |= RT_CONSOLE_ABNORMAL;
}
long sys_fcntl(u64 *frame);
long sys_fdclose(u64 *frame);
long sys_fdcreate(u64 *frame);
long sys_fddir(u64 *frame);
long sys_fdopen(u64 *frame);
long sys_fdread(u64 *frame);
long sys_fdunlink(u64 *frame);
long sys_fdwrite(u64 *frame);
long sys_fork(u64 *frame);
long sys_admin_request(u64 *frame);
long sys_futex(u64 *frame);
long sys_get_robust_list(u64 *frame);
long sys_getcpu(u64 *frame);
long sys_getdents64(u64 *frame);
long sys_getitimer(u64 *frame);
long sys_getpgid(u64 *frame);
long sys_getpid(u64 *frame);
long sys_getpriority(u64 *frame);
long sys_getrandom(u64 *frame);
long sys_getsid(u64 *frame);
long sys_gettid(u64 *frame);
long sys_gettimeofday(u64 *frame);
long sys_hvc(u64 *frame);
long sys_ioctl(u64 *frame);
long sys_kill(u64 *frame);
long sys_listen(u64 *frame);
long sys_lseek(u64 *frame);
long sys_mmap(u64 *frame);
long sys_mprotect(u64 *frame);
long sys_mq_close(u64 *frame);
long sys_mq_open(u64 *frame);
long sys_mq_receive(u64 *frame);
long sys_mq_send(u64 *frame);
long sys_mq_unlink(u64 *frame);
long sys_msg_pulse(u64 *frame);
long sys_msg_read(u64 *frame);
long sys_msg_recv(u64 *frame);
long sys_msg_reply(u64 *frame);
long sys_msg_send(u64 *frame);
long sys_munmap(u64 *frame);
long sys_name_attach(u64 *frame);
long sys_name_detach(u64 *frame);
long sys_name_open(u64 *frame);
long sys_nanosleep(u64 *frame);
long sys_chdir(u64 *frame);
long sys_dup(u64 *frame);
long sys_faccessat(u64 *frame);
long sys_faccessat2(u64 *frame);
long sys_fchdir(u64 *frame);
long sys_fchmodat(u64 *frame);
long sys_fstat(u64 *frame);
long sys_ftruncate(u64 *frame);
long sys_getcwd(u64 *frame);
long sys_mkdirat(u64 *frame);
long sys_newfstatat(u64 *frame);
long sys_openat(u64 *frame);
long sys_pipe(u64 *frame);
long sys_pipe2(u64 *frame);
long sys_renameat(u64 *frame);
long sys_renameat2(u64 *frame);
long sys_sync(u64 *frame);
long sys_umask(u64 *frame);
long sys_unlinkat(u64 *frame);
long sys_utimensat(u64 *frame);
long sys_ppoll(u64 *frame);
long sys_read(u64 *frame);
long sys_readv(u64 *frame);
long sys_recvfrom(u64 *frame);
long sys_rlimit_self(u64 *frame);
long sys_rt_sigpending(u64 *frame);
long sys_rt_sigprocmask(u64 *frame);
long sys_rt_sigreturn(u64 *frame);
long sys_rt_sigsuspend(u64 *frame);
long sys_sched_get_priority_max(u64 *frame);
long sys_sched_get_priority_min(u64 *frame);
long sys_sched_getaffinity(u64 *frame);
long sys_sched_getparam(u64 *frame);
long sys_sched_getscheduler(u64 *frame);
long sys_sched_rr_get_interval(u64 *frame);
long sys_sched_setaffinity(u64 *frame);
long sys_sched_setparam(u64 *frame);
long sys_sched_setscheduler(u64 *frame);
long sys_sched_yield(u64 *frame);
long sys_sendto(u64 *frame);
long sys_set_robust_list(u64 *frame);
long sys_set_tid_address(u64 *frame);
long sys_setitimer(u64 *frame);
long sys_setpgid(u64 *frame);
long sys_setpriority(u64 *frame);
long sys_setsid(u64 *frame);
long sys_shm_attach(u64 *frame);
long sys_shm_create(u64 *frame);
long sys_shm_destroy(u64 *frame);
long sys_shm_detach(u64 *frame);
long sys_shutdown(u64 *frame);
long sys_sigaction(u64 *frame);
long sys_sigaltstack(u64 *frame);
long sys_sigqueueinfo(u64 *frame);
long sys_sigtimedwait(u64 *frame);
long sys_socket(u64 *frame);
long sys_sysinfo(u64 *frame);
long sys_timer_create(u64 *frame);
long sys_timer_delete(u64 *frame);
long sys_timer_getoverrun(u64 *frame);
long sys_timer_gettime(u64 *frame);
long sys_timer_settime(u64 *frame);
long sys_uid0(u64 *frame);
long sys_uname(u64 *frame);
long sys_uuid_get(u64 *frame);
long sys_wait4(u64 *frame);
long sys_write(u64 *frame);
long sys_writev(u64 *frame);

#endif /* SYS_INTERNAL_H */
