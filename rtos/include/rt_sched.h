/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef RT_SCHED_H
#define RT_SCHED_H

/* Fragment of rtos.h, included in place; not self-contained. */

#define RT_READY  0u
#define RT_RUN    1u
#define RT_SLEEP  2u
#define RT_BLOCK  3u
#define RT_DEAD   4u
#define RT_FREE   5u   /* BSS zero means RT_READY. */
#define RT_CREATING 6u

struct rt_task {
    u64 sp;
    void (*entry)(void *arg);
    void *arg;
    u32 prio;
    u32 state;
    u32 wait_mask;
    u64 wake_tick;
    u32 slice_left;
    struct rt_task *next;
    struct rt_task *wq_next;
    char name[12];
    u32 base_prio;
    /* Keep the FP save area in sync with rt_fp.c. */
    u64 q[64] __attribute__((aligned(16)));
    u64 fpcr;
    u64 fpsr;
    u32 cpu;
    u64 pend_deadline;
    struct rt_task **pend_qh;
    struct rt_task **pend_qt;
    struct rt_task *pend_owner;
    u32 timed_out;
    u32 low_warned;
    /* User SP lives outside the exception frame. */
    u64 usp;
    u64 ksp;
    u32 el0;
    u32 leaving; /* Serialized with clone publication. */
    u64 ttbr;
    struct rt_proc *proc;
    struct rt_proc *fut_proc;
    u64 fut_va;
    u32 fut_woken;
    u32 sig_intr;
    u64 tpidr_el0;
    u64 ctid;
    u64 tid;
    u32 sig_pending;
    u32 wait_src;
    u64 sig_val;
    u32 cpart;
    int nice; /* Exact user value, independent of PI donations. */
    /* lookup and optional open/accept result */
    struct rt_open_file *fd_pins[2];
    struct rt_mutex *pend_mutex;     /* only while linked on a PI wait queue */
    /* per-thread robust futex list (0 = unset) */
    u64 robust_head;
    u32 robust_len;
    u32 stop, parked, target_cpu;
    u64 incarnation, last_callback;
    struct {
        u64 generation, stopped, callback, drained, released, reused;
    } retirement;
    struct rt_hrtimer *sleep_timer;
    unsigned long *pend_lock; /* semaphore or queue owning the linked wait */
    struct rt_mq *mq_active;
};
typedef struct rt_task rt_task_t;

/* Native priorities outside the nice bands saturate at the ABI limits. */
static inline int rt_nice_from_base(u32 base)
{
    int n = ((int)base - 16) * 2;

    return n < -20 ? -20 : n > 19 ? 19 : n;
}

void rt_set_nice(rt_task_t *t, int nice);
_Static_assert(__builtin_offsetof(rt_task_t, usp) == 672, "RT_TASK_USP=672");
_Static_assert(__builtin_offsetof(rt_task_t, ksp) == 680, "RT_TASK_KSP=680");
_Static_assert(__builtin_offsetof(rt_task_t, el0) == 688, "RT_TASK_EL0=688");
_Static_assert(__builtin_offsetof(rt_task_t, ttbr) == 696, "RT_TASK_TTBR=696");
_Static_assert(__builtin_offsetof(rt_task_t, tpidr_el0) == 736, "RT_TASK_TPIDR=736");
_Static_assert(__builtin_offsetof(rt_task_t, ctid) == 744, "RT_TASK_CTID=744");
_Static_assert(__builtin_offsetof(rt_task_t, tid) == 752, "RT_TASK_TID=752");
_Static_assert(__builtin_offsetof(rt_task_t, sig_pending) == 760,
               "RT_TASK_SIGPEND=760");
_Static_assert(__builtin_offsetof(rt_task_t, sig_val) == 768,
               "RT_TASK_SIGVAL=768");

_Static_assert(__builtin_offsetof(rt_task_t, q) == 96, "RT_TASK_Q=96");
_Static_assert(__builtin_offsetof(rt_task_t, fpcr) == 608, "RT_TASK_FPCR=608");

extern rt_task_t *volatile rt_cur_arr[RT_NCPU];
extern volatile u64 rt_ticks;

static inline u32 rt_cpu_id(void)
{
    u64 v;

    __asm__ volatile("mrs %0, tpidr_el1" : "=r"(v));
    return (u32)v;
}

#define rt_cur (rt_cur_arr[rt_cpu_id()])

static inline u64 rt_lifecycle_stamp(void)
{
    u64 cycles;

    __asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(cycles) :: "memory");
    return cycles;
}

static inline char *rt_cur_sp(void)
{
    char *p;

    __asm__ volatile("mov %0, sp" : "=r"(p));
    return p;
}

rt_task_t *rt_task_create(const char *name, void (*entry)(void *),
                          void *arg, u32 prio);
rt_task_t *rt_task_create_cpu(const char *name, void (*entry)(void *),
                             void *arg, u32 prio, u32 cpu);
void rt_task_exit(void) __attribute__((noreturn));
void rt_sleep_ticks(u64 n);
void rt_block_rx(void);
const char *rt_state_name(u32 s);

rt_task_t *rt_task_prepare_el0(const char *name, void (*entry)(void *),
                               void *arg, u32 prio, void *ustack_top);
void rt_task_cancel_prepared(rt_task_t *task);
void rt_syscall_dispatch(u64 *frame);
void rt_el0_return(u64 *frame);
void rt_el0_fault(u64 *frame);
u64  rt_pid_of(rt_task_t *t);
void rt_mm0_init(void);
extern u64 rt_el0_tramp[RT_NCPU][4];
extern char rt_shell_ustack[16384];

#endif /* RT_SCHED_H */
