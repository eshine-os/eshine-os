/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "miniuart.h"
#include "gic.h"

#define RING_SLOTS 4
#define RING_ITEMS 8

static rt_sem_t sem_empty;
static rt_sem_t sem_full;
static rt_mutex_t demo_mutex;

static void producer_task(void *arg)
{
    unsigned int i;

    (void)arg;
    for (i = 1; i <= RING_ITEMS; i++) {
        rt_sem_take(&sem_empty);
        rt_puts_u64("semdemo: p", i, "\n");
        rt_sem_give(&sem_full);
    }
    rt_puts("semdemo: ring filled (8)\n");
}

static void consumer_task(void *arg)
{
    unsigned int i;

    (void)arg;
    for (i = 1; i <= RING_ITEMS; i++) {
        rt_sem_take(&sem_full);
        rt_puts_u64("semdemo: c", i, "\n");
        rt_sem_give(&sem_empty);
    }
    rt_puts("semdemo: ring done (8/8)\n");
}

void rt_demo_sem(void)
{
    rt_sem_init(&sem_empty, RING_SLOTS);
    rt_sem_init(&sem_full, 0);
    if (!rt_task_create("producer", producer_task, NULL, 7) ||
        !rt_task_create("consumer", consumer_task, NULL, 9))
        rt_puts("semdemo: pool full\n");
}

static void contender_task(void *arg)
{
    (void)arg;
    rt_puts("mutex: contender locking\n");
    rt_mutex_take(&demo_mutex);
    rt_puts("mutex: contender locked\n");
    rt_sleep_ticks(80);
    rt_puts("mutex: contender unlocking\n");
    rt_mutex_give(&demo_mutex);
    rt_puts("mutex: contender released\n");
}

static void waiter_task(void *arg)
{
    (void)arg;
    if (rt_mutex_give(&demo_mutex) == -1)
        rt_puts("mutex: give denied (not owner)\n");
    rt_puts("mutex: waiter wants lock\n");
    rt_mutex_take(&demo_mutex);
    rt_puts("mutex: waiter locked (after block)\n");
    rt_mutex_take(&demo_mutex);
    rt_puts("mutex: recursive take 2 ok\n");
    rt_mutex_give(&demo_mutex);
    rt_mutex_give(&demo_mutex);
    rt_puts("mutex: waiter done\n");
}

void rt_demo_mutex(void)
{
    rt_mutex_init(&demo_mutex);
    if (!rt_task_create("contender", contender_task, NULL, 6) ||
        !rt_task_create("waiter", waiter_task, NULL, 8))
        rt_puts("mutexdemo: pool full\n");
}

static rt_mutex_t pi_mutex;

static void pi_high(void *arg)
{
    (void)arg;
    rt_sleep_ticks(100);
    rt_puts("pi: high wants lock\n");
    rt_mutex_take(&pi_mutex);
    rt_puts("pi: high got lock (after boost)\n");
    rt_mutex_give(&pi_mutex);
}

static void pi_mid(void *arg)
{
    u64 t0;
    u64 last = 0;

    (void)arg;
    rt_sleep_ticks(50);
    rt_puts("pi: mid spinning (starving low)\n");
    t0 = rt_ticks;
    while (rt_ticks - t0 < 400) {
        if (rt_ticks != t0 && (rt_ticks - t0) % 100 == 0 &&
            rt_ticks != last) {
            last = rt_ticks;
            rt_puts("pi: mid spinning\n");
        }
    }
    rt_puts("pi: mid done\n");
}

static void pi_low(void *arg)
{
    u64 t0;

    (void)arg;
    rt_mutex_take(&pi_mutex);
    rt_puts_u64("pi: low in CS at prio ", rt_cur->prio, "\n");
    t0 = rt_ticks;
    while (rt_ticks - t0 < 150)
        ;
    rt_puts_u64("pi: low running at prio ", rt_cur->prio, " (boosted)\n");
    rt_puts("pi: low done (boosted)\n");
    rt_mutex_give(&pi_mutex);
    rt_puts_u64("pi: low restored prio ", rt_cur->prio, "\n");
}

void rt_demo_pi(void)
{
    rt_mutex_init(&pi_mutex);
    if (!rt_task_create("pihigh", pi_high, NULL, 6) ||
        !rt_task_create("pimid", pi_mid, NULL, 7) ||
        !rt_task_create("pilow", pi_low, NULL, 9))
        rt_puts("pidemo: pool full\n");
}

void rt_demo_fpdual(void)
{
    if (!rt_task_create("fpdA", rt_fp_dual_a_task, NULL, 11) ||
        !rt_task_create("fpdB", rt_fp_dual_task, NULL, 11))
        rt_puts("fpdual: pool full\n");
}

static rt_event_t demo_event;

static void evt_waiter_and(void *arg)
{
    u32 got;

    (void)arg;
    rt_puts("evt: waiter waiting AND {A|B}\n");
    rt_event_wait(&demo_event, 0x5u, 1, &got);
    rt_puts("evt: waiter fired flags=0x5\n");
}

static void evt_waiter_or(void *arg)
{
    u32 got;

    (void)arg;
    rt_puts("evt: or-waiter waiting OR {C}\n");
    rt_event_wait(&demo_event, 0x8u, 0, &got);
    rt_puts("evt: OR fired flags=0x8\n");
}

static void evt_setter(void *arg)
{
    (void)arg;
    rt_sleep_ticks(50);
    rt_event_set(&demo_event, 0x1u);
    rt_puts("evt: A set (waiter stays)\n");
    rt_sleep_ticks(50);
    rt_event_set(&demo_event, 0x4u);
    rt_puts("evt: B set (AND met)\n");
    rt_sleep_ticks(50);
    rt_event_set(&demo_event, 0x8u);
    rt_puts("evt: C set (OR path)\n");
}

void rt_demo_event(void)
{
    rt_event_init(&demo_event);
    if (!rt_task_create("evtand", evt_waiter_and, NULL, 8) ||
        !rt_task_create("evtor", evt_waiter_or, NULL, 9) ||
        !rt_task_create("evtset", evt_setter, NULL, 6))
        rt_puts("eventdemo: pool full\n");
}

static rt_queue_t demo_queue;

static void q_producer(void *arg)
{
    unsigned int i;

    (void)arg;
    for (i = 1; i <= 16; i++) {
        if (i == 9)
            rt_puts("q: ring full, sender blocked\n");
        rt_queue_send(&demo_queue, 0x1000u + i);
        rt_puts_u64("q: sent ", i, "\n");
    }
    rt_puts("q: producer done 16\n");
}

static void q_consumer(void *arg)
{
    unsigned int i;
    u64 msg;

    (void)arg;
    for (i = 1; i <= 16; i++) {
        rt_queue_recv(&demo_queue, &msg);
        rt_puts_u64("q: got ", i, "\n");
        rt_sleep_ticks(2);
    }
    rt_puts("q: done 16/16\n");
}

void rt_demo_queue(void)
{
    rt_queue_init(&demo_queue, 8);
    if (!rt_task_create("qprod", q_producer, NULL, 7) ||
        !rt_task_create("qcons", q_consumer, NULL, 9))
        rt_puts("queuedemo: pool full\n");
}

static u64 smp_cnt[RT_NCPU];

static void smp_counter(void *arg)
{
    u64 me = (u64)arg;
    u64 t0 = rt_ticks;
    u64 last = 0;

    while (rt_ticks - t0 < 300) {
        smp_cnt[me]++;
        if (rt_ticks - t0 >= last + 100) {
            last = rt_ticks - t0;
            rt_puts_u64(me ? "cpu1: n=" : "cpu0: n=", smp_cnt[me], "\n");
        }
    }
    rt_puts_u64(me ? "cpu1: done=" : "cpu0: done=", smp_cnt[me], "\n");
}

void rt_demo_smp(void)
{
    smp_cnt[0] = smp_cnt[1] = 0;
    if (!rt_task_create_cpu("smp0", smp_counter, (void *)0UL, 12, 0) ||
        !rt_task_create_cpu("smp1", smp_counter, (void *)1UL, 12, 1))
        rt_puts("smpdemo: pool full\n");
}

void rt_demo_smpstat(void)
{
    rt_puts_u64("smp: cpu1 gicr1_en=",
                (u64)vgicr_read(0x20000UL + GICR_SGI + GICR_ISENABLER0),
                "\n");
}

static void ipi_sleeper(void *arg)
{
    unsigned int i;

    (void)arg;
    for (i = 1; i <= 3; i++) {
        rt_sleep_ticks(100);
        rt_puts_u64("ipi: cpu1 awake ", i, "\n");
    }
    rt_puts("ipi: sleeper done\n");
}

static void ipi_main(void *arg)
{
    unsigned int i;
    unsigned long rx0 = rt_ipi_rx(0);

    (void)arg;
    rt_ipi_echo = 1u;
    for (i = 0; i < 20; i++) {
        rt_ipi(1);
        rt_sleep_ticks(5);
    }
    rt_sleep_ticks(20);
    rt_ipi_echo = 0u;
    rt_puts_u64("ipi: rx1=", rt_ipi_rx(1), "\n");
    rt_puts_u64("ipi: rx0=", rt_ipi_rx(0) - rx0, " roundtrips\n");
}

void rt_demo_ipi(void)
{
    /* Run the IPI test in its own task so the shell can block on input. */
    if (!rt_task_create_cpu("ipi1", ipi_sleeper, NULL, 9, 1)) {
        rt_puts("ipidemo: pool full\n");
        return;
    }
    if (!rt_task_create("ipimain", ipi_main, NULL, 8)) {
        rt_puts("ipidemo: pool full\n");
        return;
    }
}

void rt_demo_fpsmp(void)
{
    if (!rt_task_create_cpu("fpa0", rt_fp_smp_a_task, NULL, 13, 0) ||
        !rt_task_create_cpu("fpb1", rt_fp_smp_b_task, NULL, 13, 1))
        rt_puts("fpsmp: pool full\n");
}

static rt_sem_t tmo_sem;
static rt_mutex_t tmo_mtx;
static rt_queue_t tmo_q;

static void tmo_report(const char *tag, long r)
{
    rt_puts("tmo: ");
    rt_puts(tag);
    if (r == RT_TIMEOUT)
        rt_puts(" ret=-2\n");
    else if (r == 0)
        rt_puts(" ret=0\n");
    else
        rt_puts(" ret=?\n");
}

static void tmo_a(void *arg)
{
    long r;

    (void)arg;
    r = rt_sem_take_to(&tmo_sem, 0);
    tmo_report("sem nowait", r);
    rt_queue_send(&tmo_q, 0x11);
    rt_queue_send(&tmo_q, 0x22);
    rt_queue_send(&tmo_q, 0x33);
    rt_queue_send(&tmo_q, 0x44);
    r = rt_queue_send_to(&tmo_q, 42, 30);
    tmo_report("q send", r);
    rt_sleep_ticks(20);
    rt_sem_give(&tmo_sem);
    rt_sleep_ticks(200);
    rt_puts("tmo: a done\n");
}

static void tmo_b(void *arg)
{
    long r;
    u64 m;
    unsigned int got = 0, i;

    (void)arg;
    r = rt_sem_take_to(&tmo_sem, 30);
    tmo_report("sem timeout", r);
    r = rt_sem_take_to(&tmo_sem, 200);
    tmo_report("sem got", r);
    r = rt_mutex_take_to(&tmo_mtx, 40);
    tmo_report("mutex timeout", r);
    for (i = 0; i < 4; i++)
        if (rt_queue_recv_to(&tmo_q, &m, 0) == 0)
            got++;
    rt_puts(got == 4 ? "tmo: q drain 4 ret=0\n" : "tmo: q drain != 4\n");
    r = rt_queue_recv_to(&tmo_q, &m, 20);
    tmo_report("q recv timeout", r);
    rt_puts("tmo: b done\n");
}

static void tmo_c(void *arg)
{
    unsigned int i;

    (void)arg;
    rt_mutex_take(&tmo_mtx);
    for (i = 0; i < 10; i++) {
        rt_sleep_ticks(10);
        rt_puts_u64("tmo: c prio ", rt_cur->prio, "\n");
    }
    rt_mutex_give(&tmo_mtx);
    rt_puts("tmo: c done\n");
}

void rt_demo_tmo(void)
{
    rt_sem_init(&tmo_sem, 0);
    rt_mutex_init(&tmo_mtx);
    rt_queue_init(&tmo_q, 4);
    if (!rt_task_create("tmo_c", tmo_c, NULL, 14) ||
        !rt_task_create("tmo_b", tmo_b, NULL, 9) ||
        !rt_task_create("tmo_a", tmo_a, NULL, 8))
        rt_puts("tmodemo: pool full\n");
}

static char *cur_sp(void)
{
    char *p;

    __asm__ volatile("mov %0, sp" : "=r"(p));
    return p;
}

static void deep_recurse(char *stop, u64 *acc)
{
    volatile u64 pat[8];
    unsigned int i;

    for (i = 0; i < 8; i++)
        pat[i] = 0xD00D0000 + i;
    if (cur_sp() > stop)
        deep_recurse(stop, acc);
    for (i = 0; i < 8; i++)
        *acc += pat[i];
}

static void deepdiver_task(void *arg)
{
    char *limit = rt_cur_stack_limit();
    u64 acc = 0;
    u64 d;

    (void)arg;
    d = rt_daif_save();
    if (limit)
        deep_recurse(limit + 256, &acc);
    rt_daif_load(d);
    rt_puts("stkdemo: dived\n");
    for (;;)
        rt_sleep_ticks(60000);
}

static void over_recurse(char *stop, u64 *acc)
{
    volatile u64 pat[8];
    unsigned int i;

    for (i = 0; i < 8; i++)
        pat[i] = 0xF00D0000 + i;
    if (cur_sp() > stop)
        over_recurse(stop, acc);
    for (i = 0; i < 8; i++)
        *acc += pat[i];
}

static void overflower_task(void *arg)
{
    char *floor = rt_cur_stack_floor();
    u64 acc = 0;
    u64 d;

    (void)arg;
    if (!floor) {
        rt_puts("overflow: no pool stack\n");
        return;
    }
    d = rt_daif_save();
    over_recurse(floor, &acc);
    rt_daif_load(d);
    for (;;)
        __asm__ volatile("wfi");
}

void rt_demo_stk(void)
{
    if (!rt_task_create("deepdiver", deepdiver_task, NULL, 11))
        rt_puts("stkdemo: pool full\n");
}

void rt_demo_overflow(void)
{
    if (!rt_task_create("overflower", overflower_task, NULL, 11))
        rt_puts("overflow: pool full\n");
}

static rt_timer_t swt_os, swt_pd, swt_late;
static unsigned int swt_pd_count;

static void swt_oneshot_cb(void *arg, u64 generation)
{
    (void)generation;
    (void)arg;
    rt_puts("swt: oneshot fired\n");
}

static void swt_periodic_cb(void *arg, u64 generation)
{
    (void)generation;
    (void)arg;
    swt_pd_count++;
    rt_puts_u64("swt: periodic ", swt_pd_count, "\n");
    if (swt_pd_count >= 3) {
        rt_puts("swt: periodic stopped\n");
        rt_timer_stop(&swt_pd);
    }
}

static void swt_late_cb(void *arg, u64 generation)
{
    (void)generation;
    (void)arg;
    rt_puts("swt: late fired\n");
}

static void swt_driver_task(void *arg)
{
    (void)arg;
    rt_sleep_ticks(20);
    rt_timer_stop(&swt_late);
    rt_puts("swt: cancelled\n");
    rt_sleep_ticks(60);
    rt_puts("swt: done\n");
}

void rt_demo_swt(void)
{
    rt_timer_init(&swt_os, swt_oneshot_cb, NULL);
    rt_timer_init(&swt_pd, swt_periodic_cb, NULL);
    rt_timer_init(&swt_late, swt_late_cb, NULL);
    swt_pd_count = 0;
    if (rt_timer_start(&swt_os, 30, 0, 0) || rt_timer_start(&swt_pd, 15, 1, 0) ||
        rt_timer_start(&swt_late, 50, 0, 0)) {
        rt_puts("swtdemo: timer pool full\n");
        return;
    }
    if (!rt_task_create("swtdrv", swt_driver_task, NULL, 9))
        rt_puts("swtdemo: pool full\n");
}

static volatile unsigned int irq_chain_count;
static void (*irq_uart_prev)(void);

static void irq_wrap_uart(void)
{
    irq_chain_count++;
    if (irq_uart_prev)
        irq_uart_prev();
}

static void irqdemo_task(void *arg)
{
    int budget = 40;

    (void)arg;
    while (!irq_chain_count && --budget)
        rt_sleep_ticks(5);
    rt_puts_u64("irq: chained ", irq_chain_count, "\n");
    rt_irq_swap_uart(irq_uart_prev);
    rt_puts("irqdemo: done\n");
}

void rt_demo_irq(void)
{
    irq_chain_count = 0;
    if (!rt_task_create("irqdemo", irqdemo_task, NULL, 9)) {
        rt_puts("irqdemo: pool full\n");
        return;
    }
    irq_uart_prev = rt_irq_swap_uart(irq_wrap_uart);
}

static void low_recurse(char *stop, u64 *acc)
{
    volatile u64 pad[4];

    pad[0] = 1;
    if (rt_cur_sp() > stop) {
        low_recurse(stop, acc);
    } else {
        u64 end = rt_ticks + 30;

        while ((long long)(rt_ticks - end) < 0)
            pad[0] = pad[0] * 3 + 1;
    }
    *acc += pad[0];
}

static void lowrunner_task(void *arg)
{
    char *lim = rt_cur_stack_limit();
    u64 acc = 0;

    (void)arg;
    if (!lim) {
        rt_puts("lowdemo: no pool stack\n");
        return;
    }
    low_recurse(lim + RT_GUARD_LINE + 256, &acc);
    rt_puts("lowdemo: done\n");
}

void rt_demo_low(void)
{
    if (!rt_task_create("lowrunner", lowrunner_task, NULL, 11))
        rt_puts("lowdemo: pool full\n");
}
