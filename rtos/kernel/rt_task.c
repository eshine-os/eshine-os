/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "miniuart.h"

rt_task_t *volatile rt_cur_arr[RT_NCPU];
volatile u64 rt_ticks;

static rt_task_t pool[RT_POOL_MAX];
static unsigned long task_slot_lock;
static u32 pinned;
_Static_assert(RT_POOL_MAX <= 32, "group bitmap");

/* Publication has closed. Include a member in its final switch, even
 * when it has already published DEAD. Never wait under the slot lock. */
u32 rt_group_pin(struct rt_proc *p)
{
    u64 d = rt_spin_lock(&task_slot_lock);
    u32 mask = 0;

    for (u32 i = 0; i < RT_POOL_MAX; i++) {
        rt_task_t *t = &pool[i];

        if (t->state != RT_FREE && t->state != RT_CREATING &&
            t != rt_cur && t->proc == p)
            mask |= 1u << i;
    }
    pinned |= mask;
    rt_spin_unlock(&task_slot_lock, d);
    return mask;
}

void rt_group_release(u32 mask)
{
    u64 d = rt_spin_lock(&task_slot_lock);

    for (u32 bits = mask; bits; bits &= bits - 1) {
        u32 i = __builtin_ctz(bits);
        rt_task_t *t = &pool[i];

        if (t->state != RT_DEAD || !t->retirement.stopped ||
            t->retirement.drained < t->retirement.stopped ||
            t->retirement.drained < t->retirement.callback ||
            t->sleep_timer || t->pend_qh || t->fd_pins[0] || t->fd_pins[1])
            rt_panic("group reference retained", i);
        t->proc = NULL;
        t->retirement.released = rt_lifecycle_stamp();
    }
    pinned &= ~mask;
    rt_spin_unlock(&task_slot_lock, d);
}

/* Zero denotes RT_READY. Mark every slot free before creating tasks. */
void rt_task_pool_init(void)
{
    unsigned int i;

    for (i = 0; i < RT_POOL_MAX; i++)
        pool[i].state = RT_FREE;
}

rt_task_t *rt_pool_base(void)
{
    return pool;
}

/*
 * EL0 exceptions use a per-CPU scratch area before switching to the task's
 * kernel stack.
 */
u64 rt_el0_tramp[RT_NCPU][4] __attribute__((aligned(16)));
static u64 rt_kstacks[RT_POOL_MAX][512] __attribute__((aligned(16)));
static u8 task_stacks[RT_POOL_MAX][4368] __attribute__((aligned(16)));
#define STK_MAGIC_OFF 264u
#define STK_USABLE    (STK_MAGIC_OFF + sizeof(u64))
#define RT_STACK_MAGIC 0x544B434753544B52ULL
static rt_task_t idle_tasks[RT_NCPU];

static rt_task_t *task_alloc_kernel(const char *name, void (*entry)(void *),
                             void *arg, u32 prio, u32 cpu)
{
    unsigned int i, slot;
    rt_task_t *t = NULL;
    u64 d = rt_spin_lock(&task_slot_lock);

    for (i = 0; i < RT_POOL_MAX; i++) {
        if (pinned & (1u << i))
            continue;
        if (pool[i].state == RT_FREE || pool[i].state == RT_DEAD) {
            unsigned int c;
            int hosting = 0;

            if (pool[i].state == RT_DEAD) {
                for (c = 0; c < RT_NCPU; c++)
                    if (__atomic_load_n(&rt_cur_arr[c], __ATOMIC_ACQUIRE) == &pool[i])
                        hosting = 1;
                if (hosting)
                    continue;
            }
            t = &pool[i];
            if (t->incarnation && t->retirement.generation == t->incarnation) {
                if (!t->retirement.released)
                    rt_panic("early task reuse", i);
                t->retirement.reused = rt_lifecycle_stamp();
            }
            t->last_callback = 0;
            t->incarnation++;
            t->stop = t->parked = 0;
            t->sleep_timer = NULL;
            t->proc = NULL;
            t->tid = 0;
            t->ctid = 0;
            t->leaving = 0;
            t->state = RT_CREATING;
            slot = i;
            break;
        }
    }
    rt_spin_unlock(&task_slot_lock, d);
    if (!t)
        return NULL;
    for (i = 0; i < sizeof(t->name); i++)
        t->name[i] = 0;
    for (i = 0; i < sizeof(t->name) - 1 && name[i]; i++)
        t->name[i] = name[i];
    *(u64 *)&task_stacks[slot][STK_MAGIC_OFF] = RT_STACK_MAGIC;
    {
        u64 *w = (u64 *)&task_stacks[slot][STK_USABLE];
        u64 *end = (u64 *)&task_stacks[slot][sizeof(task_stacks[slot])];

        while (w < end)
            *w++ = 0xA5A5A5A5A5A5A5A5ULL;
    }
    /* Clear the previous task's wait and FP state before publication. */
    for (i = 0; i < 64; i++)
        t->q[i] = 0;
    t->fpcr = 0;
    t->fpsr = 0;
    t->pend_deadline = 0;
    t->pend_qh = NULL;
    t->pend_qt = NULL;
    t->mq_active = NULL;
    __atomic_store_n(&t->pend_owner, NULL, __ATOMIC_RELEASE);
    t->pend_mutex = NULL;
    t->pend_lock = NULL;
    t->robust_head = 0;
    t->robust_len = 0;
    t->timed_out = 0;
    t->low_warned = 0;
    t->ttbr = 0;
    t->fd_pins[0] = t->fd_pins[1] = NULL;
    t->entry = entry;
    t->arg = arg;
    t->prio = prio < RT_NPRIO ? prio : RT_NPRIO - 1;
    t->base_prio = t->prio;
    t->nice = rt_nice_from_base(t->prio);
    /* Publish RT_READY only when the task is linked into its ready queue. */
    t->state = RT_CREATING;
    t->wait_mask = 0;
    t->wq_next = NULL;
    t->wake_tick = 0;
    t->slice_left = RT_SLICE;
    t->sig_pending = 0;
    t->sig_val = 0;
    t->wait_src = RT_WSRC_NONE;
    t->cpart = 0;
    t->el0 = 0;                     /* Clear stale user state. */
    t->cpu = (cpu < RT_NCPU) ? cpu : rt_cpu_id();
    t->target_cpu = t->cpu;
    rt_frame_init(t, task_stacks[slot] + sizeof(task_stacks[slot]), entry, arg);
    return t;
}

rt_task_t *rt_task_create_cpu(const char *name, void (*entry)(void *),
                              void *arg, u32 prio, u32 cpu)
{
    rt_task_t *t = task_alloc_kernel(name, entry, arg, prio, cpu);

    if (t)
        rt_ready_push(t);
    return t;
}

rt_task_t *rt_task_create(const char *name, void (*entry)(void *),
                          void *arg, u32 prio)
{
    return rt_task_create_cpu(name, entry, arg, prio, rt_cpu_id());
}

static unsigned int pool_slot_of(const rt_task_t *t);

u64 rt_pid_of(rt_task_t *t)
{
    unsigned int slot;

    if (t && t->proc)
        return (u64)t->proc->pid;
    slot = pool_slot_of(t);
    return slot < RT_POOL_MAX ? (u64)(slot + 1) : 0;
}

rt_task_t *rt_task_prepare_el0(const char *name, void (*entry)(void *),
                              void *arg, u32 prio, void *ustack_top)
{
    rt_task_t *t = task_alloc_kernel(name, entry, arg, prio, rt_cpu_id());

    if (!t)
        return NULL;
    t->el0 = 1;
    {
        u32 slot;

        for (slot = 0; slot < RT_POOL_MAX; slot++)
            if (&pool[slot] == t)
                break;
        {
            register void *x0 __asm__("x0") = t;
            register void *x1 __asm__("x1") = rt_kstacks[slot] + 512;
            register void *x2 __asm__("x2") = ustack_top;
            register void (*x3)(void *) __asm__("x3") = entry;
            register void *x4 __asm__("x4") = arg;

            __asm__ volatile("bl rt_frame_init_el0"
                             :
                             : "r"(x0), "r"(x1), "r"(x2), "r"(x3),
                               "r"(x4)
                             : "x30", "memory");
        }
    }
    return t;
}

/* The creator still owns this slot and has never enqueued the task. */
void rt_task_cancel_prepared(rt_task_t *task)
{
    u64 d = rt_spin_lock(&task_slot_lock);

    task->state = RT_FREE;
    rt_spin_unlock(&task_slot_lock, d);
}

void rt_task_exit(void)
{
    rt_task_t *next;
    u64 d = rt_daif_save();

    if (rt_cur->el0)
        rt_crash_snapshot(rt_cur, NULL);
    rt_rdy_leave(rt_cur, RT_DEAD);
    /* Drop FP ownership on all CPUs before another task can reuse this slot. */
    rt_fp_drop_task(rt_cur);
    next = rt_pick_ready();
    if (!next)
        next = rt_idle_task(rt_cpu_id());
    next->state = RT_RUN;
    rt_switch_to(next, d);
    __builtin_unreachable();
}

void rt_sleep_ticks(u64 n)
{
    u64 d = rt_daif_save();

    rt_cur->wake_tick = rt_ticks + n;
    rt_cur->wait_src = RT_WSRC_SLEEP;
    rt_rdy_leave(rt_cur, RT_SLEEP);
    rt_daif_load(d);
    rt_sched();
}

void rt_block_rx(void)
{
    u64 d = rt_daif_save();

    /*
     * Close the gap between checking RX and blocking so the UART interrupt
     * cannot wake the task too early.
     */
    if (rt_rx_pending()) {
        rt_daif_load(d);
        return;
    }
    rt_cur->wait_mask = RT_RX_BIT;
    rt_cur->wait_src = RT_WSRC_RX;
    rt_rdy_leave(rt_cur, RT_BLOCK);
    rt_daif_load(d);
    rt_sched();
}

#define TASK_LIVE(t) ((t)->state != RT_FREE && (t)->state != RT_DEAD && \
                      (t)->state != RT_CREATING)

void rt_task_wake_all(u32 mask)
{
    unsigned int i;

    for (i = 0; i < RT_POOL_MAX; i++) {
        rt_task_t *t = &pool[i];

        if (TASK_LIVE(t) && t->state == RT_BLOCK && (t->wait_mask & mask)) {
            t->wait_mask = 0;
            rt_ready_push(t);
        }
    }
}

void rt_task_wake_sleepers(void);
static void rt_stack_poison(unsigned int i, rt_task_t *t, u64 lo, u64 hi)
    __attribute__((noreturn));
static void rt_queue_poison(int c, int p, unsigned long v1,
                            unsigned long v2)
    __attribute__((noreturn));

void rt_task_wake_sleepers(void)
{
    unsigned int i;

    {
        int gc, gp;
        unsigned long v1, v2;

        if (rt_rdy_audit(&gc, &gp, &v1, &v2))
            rt_queue_poison(gc, gp, v1, v2);
    }
    for (i = 0; i < RT_POOL_MAX; i++) {
        rt_task_t *t = &pool[i];

        if (t->state == RT_SLEEP && (s64)(rt_ticks - t->wake_tick) >= 0)
            rt_wake_sleeping(t);
        /*
         * Mutex and message waiters recheck expiry under their object lock.
         */
        if (TASK_LIVE(t) && t->state == RT_BLOCK && t->pend_deadline &&
            (long long)rt_ticks - (long long)t->pend_deadline >= 0) {
            if (t->wait_src == RT_WSRC_MSG) {
                rt_msg_timeout(t);
            } else if (t->wait_src == RT_WSRC_MUT) {
                rt_mutex_timeout(t);
            } else if (t->wait_src == RT_WSRC_FUTX || t->wait_src == RT_WSRC_FPI) {
                rt_futex_timeout(t);
            } else {
                rt_wait_timeout(t);
            }
        }
        if (TASK_LIVE(t) &&
            *(volatile u64 *)&task_stacks[i][STK_MAGIC_OFF] != RT_STACK_MAGIC)
            rt_panic("stack overflow", i);
        if (TASK_LIVE(t)) {
            u64 lo = t->el0 ? (u64)&rt_kstacks[i][0]
                            : (u64)&task_stacks[i][0];
            u64 hi = lo + (t->el0 ? sizeof(rt_kstacks[i])
                                  : sizeof(task_stacks[i]));

            if (t->sp < lo || t->sp >= hi ||
                (t->el0 && t->ksp != (u64)&rt_kstacks[i][0] +
                                         sizeof(rt_kstacks[i])))
                rt_stack_poison(i, t, lo, hi);
            if (t->state == RT_READY && rt_rdy_orphan(t))
                rt_stack_poison(i, t, lo, hi);
        }
    }
}


static void panic_park(void) __attribute__((noreturn));
static void panic_park(void)
{
    for (;;)
        __asm__ volatile("wfi\n\t"
                         "nop\n\t"
                         "nop" ::: "memory");
}

void rt_panic(const char *why, unsigned int slot)
{
    __asm__ volatile("msr daifset, #0xf" ::: "memory");
    if (rt_kdump_save()) {
        puts_uart("rtos panic: ");
        puts_uart(why);
        puts_uart("\ntask: ");
        if (slot < RT_POOL_MAX && pool[slot].entry)
            puts_uart(pool[slot].name);
        else
            puts_uart("?");
        puts_uart(" (cur ");
        puts_uart(rt_cur->name);
        rt_puts_hex(", cpu 0x", rt_cpu_id(), ")\ncontext: tick scan\n");
    }
    panic_park();
}

static void rt_stack_poison(unsigned int i, rt_task_t *t, u64 lo, u64 hi)
{
    __asm__ volatile("msr daifset, #0xf" ::: "memory");
    if (rt_kdump_save()) {
        puts_uart("rtos panic: stack poison (station 68 guard)\n");
        puts_uart("task: ");
        puts_uart(t->name);
        rt_puts_hex(" slot ", i, "");
        rt_puts_hex(" st 0x", t->state, "");
        rt_puts_hex(" el0 ", t->el0, "\n");
        rt_puts_hex("sp 0x", t->sp, "");
        rt_puts_hex(" dom 0x", lo, "");
        rt_puts_hex("-0x", hi, "");
        rt_puts_hex(" ksp 0x", t->ksp, "\n");
        rt_puts_hex("cur0 0x", (u64)rt_cur_arr[0], "");
        rt_puts_hex(" cur1 0x", (u64)rt_cur_arr[1], "");
        rt_puts_hex(" ticks ", rt_ticks, "\n");
    }
    panic_park();
}

static void rt_queue_poison(int c, int p, unsigned long v1,
                            unsigned long v2)
{
    __asm__ volatile("msr daifset, #0xf" ::: "memory");
    if (rt_kdump_save()) {
        puts_uart("rtos panic: queue poison (station 68 guard)\n");
        rt_puts_hex("cpu ", (u64)c, "");
        rt_puts_hex(" prio ", (u64)p, "");
        rt_puts_hex(" v1 0x", v1, "");
        rt_puts_hex(" v2 0x", v2, "");
        rt_puts_hex(" pool 0x", (u64)rt_pool_base(), "");
        rt_puts_hex("-0x", (u64)rt_pool_base() + RT_POOL_MAX, "\n");
        rt_puts_hex("cur0 0x", (u64)rt_cur_arr[0], "");
        rt_puts_hex(" cur1 0x", (u64)rt_cur_arr[1], "");
        rt_puts_hex(" ticks ", rt_ticks, "\n");
    }
    panic_park();
}

void rt_bookkeep_violation(rt_task_t *old, u64 poison_sp, u64 ksp, u64 site,
                           u64 elr, u64 spsr, u64 next, u64 sp_el1,
                           u64 sp_el0, u64 spsel)
{
    __asm__ volatile("msr daifset, #0xf" ::: "memory");
    if (rt_kdump_save()) {
        puts_uart("rtos panic: bookkeep violation (station 68C guard)\n");
        puts_uart("old: ");
        puts_uart(old->name);
        rt_puts_hex(" st 0x", old->state, "");
        rt_puts_hex(" el0 ", old->el0, "\n");
        {
            rt_task_t *n = (rt_task_t *)(unsigned long)next;

            if (n >= pool && n < pool + RT_POOL_MAX &&
                ((const char *)n - (const char *)pool) % (long)sizeof(*n) == 0) {
                puts_uart("next: ");
                puts_uart(n->name);
                rt_puts_hex(" st 0x", n->state, "");
                rt_puts_hex(" sp 0x", n->sp, "\n");
            } else {
                rt_puts_hex("next(out-of-pool) 0x", next, "\n");
            }
        }
        rt_puts_hex("site 0x", site, "\n");
        rt_puts_hex(" sp 0x", poison_sp, "");
        rt_puts_hex(" dom 0x", ksp - 4096, "-0x");
        rt_puts_hex("", ksp, "\n");
        rt_puts_hex("elr 0x", elr, "");
        rt_puts_hex(" psr 0x", spsr, "");
        rt_puts_hex(" next 0x", next, "");
        rt_puts_hex(" sp_el1 0x", sp_el1, "");
        rt_puts_hex(" sp_el0 0x", sp_el0, "");
        rt_puts_hex(" spsel 0x", spsel, "\n");
        if (poison_sp >= 0x40000000ULL && poison_sp < 0x80000000ULL) {
            u64 fx30 = *(volatile u64 *)(unsigned long)(poison_sp + 264);
            u64 fx29 = *(volatile u64 *)(unsigned long)(poison_sp + 256);
            u64 up = 0, upret = 0;

            if (fx29 >= 0x40000000ULL && fx29 < RT_USER_BASE) {
                up = *(volatile u64 *)(unsigned long)fx29;
                upret = *(volatile u64 *)(unsigned long)(fx29 + 8);
            }
            rt_puts_hex("fx30 0x", fx30, "");
            rt_puts_hex(" fx29 0x", fx29, "");
            rt_puts_hex(" up 0x", up, "");
            rt_puts_hex(" upret 0x", upret, "\n");
            rt_puts_hex("f.elr 0x",
                        *(volatile u64 *)(unsigned long)poison_sp, "");
            rt_puts_hex(" f.psr 0x",
                        *(volatile u64 *)(unsigned long)(poison_sp + 8), "");
            rt_puts_hex(" f.x0 0x",
                        *(volatile u64 *)(unsigned long)(poison_sp + 16), "\n");
        } else {
            rt_puts("fx* skipped (poison sp unmapped)\n");
        }
        rt_puts_hex("o_sp 0x", old->sp, "");
        rt_puts_hex(" o_usp 0x", old->usp, "");
        rt_puts_hex(" n_sp 0x", next ? *(u64 *)(void *)&((rt_task_t *)next)->sp : 0, "");
        rt_puts_hex(" n_usp 0x",
                    next ? *(u64 *)(void *)&((rt_task_t *)next)->usp : 0, "\n");
        rt_puts_hex("cur0 0x", (u64)rt_cur_arr[0], "");
        rt_puts_hex(" cur1 0x", (u64)rt_cur_arr[1], "");
        rt_puts_hex(" ticks ", rt_ticks, "\n");
        rt_puts_hex("x30slot 0x", rt_x30_probe[0], "");
        rt_puts_hex(" x29slot 0x", rt_x30_probe[1], "");
        rt_puts_hex(" chk_sp 0x", rt_x30_probe[2], "\n");
#ifdef RT_TRACE_RETURN
        {
            u32 k;
            u32 n = rt_resume_ring_idx < 64 ? rt_resume_ring_idx : 64;
            u32 show = n < 16 ? n : 16;

            for (k = show; k > 0; k--) {
                const u64 *e = rt_resume_ring[(rt_resume_ring_idx - k) & 63];

                rt_puts_hex("RES sp 0x", e[0], "");
                rt_puts_hex(" elr 0x", e[1], "");
                rt_puts_hex(" psr 0x", e[2], "");
                rt_puts_hex(" tp ", e[3], "\n");
            }
        }
        {
            extern u64 ghost_ring[16][4];
            extern u32 ghost_ring_idx;
            u32 k;

            for (k = 0; k < 16; k++) {
                u32 s = (ghost_ring_idx + k) & 15u;

                rt_puts_hex("R sp_el1 0x", ghost_ring[s][0], "");
                rt_puts_hex(" sel ", ghost_ring[s][1], "");
                rt_puts_hex(" tp ", ghost_ring[s][2], "");
                rt_puts_hex(" @", ghost_ring[s][3], "\n");
            }
        }
#endif
        {
            u32 k;
            u32 n = rt_irq_trace_idx < RT_IRQ_TRACE_N ?
                    rt_irq_trace_idx : RT_IRQ_TRACE_N;

            for (k = n; k > 0; k--) {
                const struct rt_irq_trace_ent *e =
                    &rt_irq_trace[(rt_irq_trace_idx - k) &
                                  (RT_IRQ_TRACE_N - 1)];
                rt_task_t *c = (rt_task_t *)(unsigned long)e->cur;
                rt_task_t *x = (rt_task_t *)(unsigned long)e->next;

                rt_puts_hex("IRQ @", e->tick, "");
                rt_puts_hex(" iar ", e->iar, "");
                puts_uart(" cur ");
                puts_uart(c >= pool && c < pool + RT_POOL_MAX ? c->name : "?");
                rt_puts_hex(" st ", e->cur_state, "");
                puts_uart(" pick ");
                puts_uart(x >= pool && x < pool + RT_POOL_MAX ?
                          x->name : (e->next ? "?" : "null"));
                rt_puts_hex(" st ", e->next_state, "");
                rt_puts_hex(" sw ", e->switched, "\n");
            }
        }
    }
    panic_park();
}

void rt_calltrace(void)
{
    u64 fp;
    u32 n = 0;

    __asm__ volatile("mov %0, x29" : "=r"(fp));
    puts_uart("calltrace:\n");
    while (fp && n < 16) {
        u64 ret = *(u64 *)(void *)(fp + 8);
        u64 nxt = *(u64 *)(void *)fp;

        if (ret < 0x40000000ULL || ret >= RT_USER_BASE)
            break;
        rt_puts_hex("  #", n, " pc=0x");
        rt_puts_hex("", ret, "\n");
        if (nxt <= fp)
            break;
        fp = nxt;
        n++;
    }
    rt_puts_hex("  frames=", n, "\n");
}

void rt_panic_fault(const char *why)
{
    u64 esr, elr, far;

    __asm__ volatile("msr daifset, #0xf" ::: "memory");
    if (rt_kdump_save()) {
        __asm__ volatile("mrs %0, esr_el1" : "=r"(esr));
        __asm__ volatile("mrs %0, elr_el1" : "=r"(elr));
        __asm__ volatile("mrs %0, far_el1" : "=r"(far));
        puts_uart("rtos panic: ");
        puts_uart(why);
        puts_uart("\ntask: ");
        puts_uart(rt_cur->name);
        rt_puts_hex(" (cpu 0x", rt_cpu_id(), ")\n");
        rt_puts_hex("esr=0x", esr, " ");
        rt_puts_hex("elr=0x", elr, " ");
        rt_puts_hex("far=0x", far, "\n");
        rt_calltrace();
    }
    panic_park();
}

static unsigned int pool_slot_of(const rt_task_t *t)
{
    if (t < pool || t >= pool + RT_POOL_MAX)
        return RT_POOL_MAX;
    return (unsigned int)(t - pool);
}

void *rt_cur_stack_limit(void)
{
    unsigned int slot = pool_slot_of(rt_cur);

    if (rt_cur->el0)
        return NULL;
    return slot < RT_POOL_MAX ? &task_stacks[slot][STK_USABLE] : NULL;
}

void *rt_cur_stack_floor(void)
{
    unsigned int slot = pool_slot_of(rt_cur);

    return slot < RT_POOL_MAX ? &task_stacks[slot][160] : NULL;
}

u32 rt_cur_stack_margin(unsigned int slot)
{
    u64 *w, *end;

    if (slot >= RT_POOL_MAX || !pool[slot].entry)
        return 0;
    w = (u64 *)&task_stacks[slot][STK_USABLE];
    end = (u64 *)&task_stacks[slot][sizeof(task_stacks[slot])];
    while (w < end && *w == 0xA5A5A5A5A5A5A5A5ULL)
        w++;
    return (u32)((unsigned char *)w - &task_stacks[slot][STK_USABLE]);
}

int rt_stack_slot_ok(unsigned int slot)
{
    if (slot >= RT_POOL_MAX || !pool[slot].entry)
        return -1;
    return *(volatile u64 *)&task_stacks[slot][STK_MAGIC_OFF] == RT_STACK_MAGIC;
}

const char *rt_state_name(u32 s)
{
    switch (s) {
    case RT_READY: return "READY";
    case RT_RUN:   return "RUN";
    case RT_SLEEP: return "SLEEP";
    case RT_BLOCK: return "BLOCK";
    default:       return "DEAD";
    }
}

rt_task_t *rt_ps_first(unsigned int *idx)
{
    *idx = 0;
    return &pool[0];
}

rt_task_t *rt_ps_next(unsigned int *idx)
{
    (*idx)++;
    if (*idx < RT_POOL_MAX)
        return &pool[*idx];
    if (*idx == RT_POOL_MAX)
        return &idle_tasks[0];
    return NULL;
}

rt_task_t *rt_task_find_by_id(u64 tid)
{
    unsigned int idx;
    rt_task_t *t;

    for (t = rt_ps_first(&idx); t; t = rt_ps_next(&idx))
        if (rt_task_is_live(t) && tid && t->tid == tid)
            return t;
    return NULL;
}

int rt_task_in_pool(rt_task_t *t)
{
    return t >= pool && t < pool + RT_POOL_MAX;
}

int rt_task_slot(rt_task_t *t)
{
    return rt_task_in_pool(t) ? (int)(t - pool) : -1;
}

rt_task_t *rt_idle_task(unsigned int cpu)
{
    return cpu < RT_NCPU ? &idle_tasks[cpu] : NULL;
}
