/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef RT_SIG_H
#define RT_SIG_H

/* Fragment of rtos.h, included in place; not self-contained. */

int rt_copy_from_user(void *dst, const void *src, u64 len);
int rt_copy_to_user(void *dst, const void *src, u64 len);
int rt_get_user_u32(u32 *dst, const void *src);
int rt_put_user_u32(void *dst, u32 val);
long rt_futex(struct rt_proc *p, u64 uaddr, u32 op, u32 val,
              u64 ticks, u64 uaddr2);
long rt_futex_wake_key(struct rt_proc *p, u64 va, u32 n);
int  rt_sig_action(struct rt_proc *p, u32 sig, u64 handler, u64 restorer,
                   u32 flags);
int  rt_sig_kill(int pid, u32 sig);
long rt_sig_queueinfo(long pid_or_tid, u32 sig, u64 value);
long rt_sig_queueinfo_ctx(long pid_or_tid, u32 sig, u64 value);
long rt_sig_timedwait(u32 sig, u64 ticks);
int  rt_sig_deliver(u64 *frame);
long rt_sig_return(u64 *frame, int *fault);
int  rt_sig_restartable(void);
void rt_sig_fork(struct rt_proc *pp, struct rt_proc *cp);
struct rt_proc *rt_proc_lookup(int pid);
void rt_futex_poke(struct rt_proc *p, u64 va, u64 delay);
void rt_fp_trap_cur(void);
void rt_fp_drop_task(rt_task_t *t);
void rt_fp_fork_copy(rt_task_t *dst, rt_task_t *src);

#endif /* RT_SIG_H */
