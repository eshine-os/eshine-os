/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "miniuart.h"
#include "gic.h"
#include "timer.h"
#include "fdt.h"
#include "hvc.h"
#include "kernel/include/version.h"
#include "eshine_log.h"

LOG_MODULE_REGISTER("boot");

static void vtimer_arm_periodic(void)
{
    u64 period = vtimer_freq() / RT_HZ;

    __asm__ volatile("msr cntv_cval_el0, %0"
                     :: "r"(vtimer_now() + period));
    __asm__ volatile("msr cntv_ctl_el0, %0" :: "r"(1UL));
}

static u64 psci_rtos_cpu_on(u64 target, void *entry, u64 ctx)
{
    register u64 x0 __asm__("x0") = 0xc4000003UL;
    register u64 x1 __asm__("x1") = target;
    register u64 x2 __asm__("x2") = (u64)entry;
    register u64 x3 __asm__("x3") = ctx;

    __asm__ volatile("hvc #0"
                     : "+r"(x0)
                     : "r"(x1), "r"(x2), "r"(x3)
                     : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11",
                       "x12", "x13", "x14", "x15", "x16", "x17", "memory");
    return x0;
}

void rtos_secondary_main(u32 cpu)
{
    rt_task_t *idle = rt_idle1_task();

    (void)cpu;
    rt_mm0_init();
    rt_cur = idle;
    idle->entry = (void (*)(void *))rt_idle_loop;
    idle->prio = RT_NPRIO - 1;
    idle->state = RT_RUN;
    idle->cpu = 1;
    idle->name[0] = 'c'; idle->name[1] = 'p'; idle->name[2] = 'u';
    idle->name[3] = '1'; idle->name[4] = ' '; idle->name[5] = 'i';
    idle->name[6] = 'd'; idle->name[7] = 'l'; idle->name[8] = 'e';
    idle->name[9] = '\0';
    idle->ksp = (u64)__cpu1_stack_top;
    idle->slice_left = RT_SLICE;
    __asm__ volatile("msr cpacr_el1, %0" :: "r"(3UL << 20));
    __asm__ volatile("isb");
    gic_secondary_frame_init(1);
    vtimer_arm_periodic();
    rt_puts_u64("cpu1: online (rtos psci) gicr1_en=",
                (u64)vgicr_read(0x20000UL + GICR_SGI + GICR_ISENABLER0),
                "\n");
    gic_guest_enable();
    rt_idle_loop();
}

static struct {
    u32 intid;
    void (*isr)(void);
    u32 wake_mask;
    u64 count;
} rt_irq_tab[RT_IRQ_MAX];

u32 rt_irq_entry(u32 idx, u32 *intid, u64 *count)
{
    if (idx >= RT_IRQ_MAX || !rt_irq_tab[idx].isr)
        return 0;
    *intid = rt_irq_tab[idx].intid;
    *count = rt_irq_tab[idx].count;
    return 1;
}

void (*rt_irq_register(u32 intid, void (*isr)(void), u32 wake_mask))(void)
{
    void (*old)(void) = NULL;
    unsigned int i;

    for (i = 0; i < RT_IRQ_MAX; i++) {
        if (rt_irq_tab[i].intid == intid && rt_irq_tab[i].isr) {
            old = rt_irq_tab[i].isr;
            rt_irq_tab[i].isr = isr;
            rt_irq_tab[i].wake_mask = wake_mask;
            return old;
        }
    }
    for (i = 0; i < RT_IRQ_MAX; i++) {
        if (!rt_irq_tab[i].isr) {
            rt_irq_tab[i].intid = intid;
            rt_irq_tab[i].isr = isr;
            rt_irq_tab[i].wake_mask = wake_mask;
            break;
        }
    }
    return old;
}

static void isr_vtimer(void)
{
    u64 period = vtimer_freq() / RT_HZ;
    u64 cval;

    if (rt_cpu_id() == 0)
        rt_ticks++;
    __asm__ volatile("mrs %0, cntv_cval_el0" : "=r"(cval));
    __asm__ volatile("msr cntv_cval_el0, %0" :: "r"(cval + period));
    __asm__ volatile("msr cntv_ctl_el0, %0" :: "r"(1UL));
    rt_tick_bookkeep();
}

static void isr_uart(void)
{
    rt_uart_drain_isr();
}

static void isr_ipi(void)
{
    rt_resched_ipi();
}

void (*rt_irq_swap_uart(void (*isr)(void)))(void)
{
    return rt_irq_register(GUEST_INTID_UART, isr, RT_RX_BIT);
}

struct rt_irq_trace_ent rt_irq_trace[RT_IRQ_TRACE_N];
u32 rt_irq_trace_idx;

static void rt_irq_trace_add(u32 iar, u32 cur_st, rt_task_t *next, u32 sw)
{
    struct rt_irq_trace_ent *e =
        &rt_irq_trace[rt_irq_trace_idx++ & (RT_IRQ_TRACE_N - 1)];

    e->tick = rt_ticks;
    e->iar = iar;
    e->switched = sw;
    e->cur = (u64)(unsigned long)rt_cur;
    e->next = (u64)(unsigned long)next;
    e->cur_state = cur_st;
    e->next_state = next ? next->state : 0xffu;
}

/* An IRQ that parks in panic will never reach the ordinary EOI. */
static u64 active_irq[RT_NCPU];

void rt_panic_eoi(void)
{
    u64 active = active_irq[rt_cpu_id()];

    vtimer_disable();
    __asm__ volatile("isb" ::: "memory");
    if (active)
        gic_eoir(active - 1);
}

rt_task_t *rt_irq_dispatch(void)
{
    u64 iar = gic_claim();
    u32 cur_st = rt_cur->state;
    rt_task_t *next = NULL, *res = NULL;
    unsigned int i;
    int hit = 0;

    if (iar != GUEST_INTID_SPURIOUS)
        active_irq[rt_cpu_id()] = iar + 1;

    for (i = 0; i < RT_IRQ_MAX; i++) {
        if (rt_irq_tab[i].isr && rt_irq_tab[i].intid == (u32)iar) {
            rt_irq_tab[i].isr();
            rt_irq_tab[i].count++;
            if (rt_irq_tab[i].wake_mask)
                rt_task_wake_all(rt_irq_tab[i].wake_mask);
            hit = 1;
            break;
        }
    }
    if (!hit && iar != GUEST_INTID_SPURIOUS) {
        static u32 unclaimed_prev;

        if (iar != unclaimed_prev) {
            unclaimed_prev = (u32)iar;
            rt_puts_u64("irq: unclaimed ", iar, "\n");
        }
    }
    if (iar != GUEST_INTID_SPURIOUS)
        gic_eoir(iar);
    active_irq[rt_cpu_id()] = 0;
    if (rt_need_switch() || rt_cur->state != RT_RUN) {
        next = rt_pick_ready();

        if (next) {
            /*
             * If the current task wins again, skip the switch to avoid saving
             * its frame twice.
             */
            rt_ready_requeue(next);
            if (next != rt_cur) {
                next->state = RT_RUN;
                if (rt_cur->state == RT_RUN)
                    rt_preempt_requeue(rt_cur);
                res = next;
            }
        }
    }
    rt_irq_trace_add((u32)iar, cur_st, next, res ? 1u : 0u);
    return res;
}

static rt_task_t *shell_task;

static void heartbeat_task(void *arg)
{
    (void)arg;
    for (;;) {
        rt_sleep_ticks(50);
        if (shell_task && shell_task->state == RT_SLEEP && hvc_fg())
            rt_puts_u64("rtos: alive tick=", rt_ticks, "\n");
    }
}

void rt_idle_loop(void)
{
    for (;;)
        rt_sched();
}

void guest_main(void)
{
    rt_task_t *idle = rt_idle_task();

    __asm__ volatile("msr tpidr_el1, %0" :: "r"(0UL));
    rt_mm0_init();
    rt_syscall_init();
    uart_pl011_init();
    rt_puts("eshine-rtos " ESHINE_VERSION_STR " @EL1 via stage-2 (vuart @trap)\n");
    rt_cur = idle;
    idle->entry = (void (*)(void *))rt_idle_loop;
    idle->prio = RT_NPRIO - 1;
    idle->state = RT_RUN;
    idle->name[0] = 'i'; idle->name[1] = 'd'; idle->name[2] = 'l';
    idle->name[3] = 'e'; idle->name[4] = '\0';
    idle->ksp = (u64)__stack_top;
    idle->slice_left = RT_SLICE;
    gic_dist_init();
    rt_blk_boot();
    fdt_check();
    __asm__ volatile("msr cpacr_el1, %0" :: "r"(3UL << 20));
    __asm__ volatile("isb");

    rt_ticks = 0;
    /*
     * PM owns first dispatch. Keep the shell off the ready queue until
     * descriptors 0..2 are bound, before init can open any files.
     */
    shell_task = rt_task_prepare_el0("shell", rt_shell_task, NULL, 5,
                                     rt_shell_ustack + sizeof(rt_shell_ustack));
    if (!shell_task)
        rt_panic("boot: shell allocation failed", 0);
    rt_proc_boot_shell(shell_task);
    rt_task_create("heartbeat", heartbeat_task, NULL, 10);
    rt_xvm_boot();
    rt_cpart_init();
    rt_srv_boot(shell_task);

    rt_irq_register(GUEST_INTID_VTIMER, isr_vtimer, 0);
    rt_irq_register(GUEST_INTID_IPI, isr_ipi, 0);
    rt_irq_register(GUEST_INTID_UART, isr_uart, RT_RX_BIT);
    vtimer_arm_periodic();

    rt_puts("uart irq on\n");
    rt_puts("virtio blk on\n");
    rt_puts("rtos: up (eshine-rtos " ESHINE_VERSION_STR ") 32-prio bitmap, tick 100Hz\n");
    LOG_INF("log core up, mods=%u\n", rt_log_mod_count());

    if (psci_rtos_cpu_on(0x80000001UL, rtos_secondary_entry, 1) != 0)
        rt_puts("smp: cpu1 cpu_on denied\n");

    /*
     * Keep interrupts masked until boot code can safely give way to a task.
     */
    gic_guest_enable();

    rt_idle_loop();
}

/* Freestanding runtime primitives required by GCC under -mstrict-align. */
void *memcpy(void *dst, const void *src, __SIZE_TYPE__ n)
{
    u8 *d = dst;
    const u8 *s = src;

    while (n--)
        *d++ = *s++;
    return dst;
}

void *memset(void *dst, int c, __SIZE_TYPE__ n)
{
    u8 *d = dst;

    while (n--)
        *d++ = (u8)c;
    return dst;
}
