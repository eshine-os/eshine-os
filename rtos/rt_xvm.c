/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"

/* The writer can reuse the payload once ack catches up with seq. */
struct xvm_win {
    volatile u64 seq;
    volatile u64 ack;
    char text[64];
};

#define XVM_WIN ((struct xvm_win *)RT_XVM_BASE)

static void xvm_srv(void *arg)
{
    struct xvm_win *w = XVM_WIN;
    static const char msg[] = "ping from vm0";
    u32 i;

    (void)arg;
    for (;;) {
        if (w->ack != w->seq) {
            u64 deadline = rt_ticks + 150;

            while (w->ack != w->seq && rt_ticks < deadline)
                rt_sleep_ticks(10);
            if (w->ack == w->seq)
                rt_puts_u64("xvm: round-trip seq=", w->seq, " ok\n");
        } else {
            for (i = 0; i < sizeof(w->text); i++)
                w->text[i] = (i < sizeof(msg) - 1) ? msg[i] : '\0';
            __asm__ volatile("dmb ishst" ::: "memory");
            w->seq++;
        }
        rt_sleep_ticks(50);
    }
}

void rt_xvm_boot(void)
{
    if (!rt_task_create("xvmsrv", xvm_srv, NULL, 15))
        rt_puts("srv: xvmsrv spawn failed\n");
}

extern u32 rt_fp_saves;

u32 rt_proc_count(void);

void rt_health_show(void)
{
    struct xvm_win *w = XVM_WIN;
    unsigned int idx = 0, tasks = 0;
    rt_task_t *t;

    while ((t = rt_ps_next(&idx)) != NULL) {
        if (t != rt_idle_task(0) && t->state != RT_FREE &&
            t->state != RT_DEAD)
            tasks++;
    }
    rt_puts_u64("health: uptime ", (u64)rt_ticks, " tick");
    rt_puts_u64(", tasks ", tasks, "");
    rt_puts_u64(", procs ", rt_proc_count(), "");
    rt_puts_u64(", fp-saves ", rt_fp_saves, "\n");
    rt_puts_u64("health: cparts ", rt_cpart_used(), "");
    rt_puts_u64(", mparts ", rt_mpart_used(), "");
    rt_puts_u64(", crashes ", rt_crash_count(), "");
    rt_puts_u64(", xvm seq ", w->seq, "");
    rt_puts_u64(" ack ", w->ack, "\n");
}

void k_dbgdemo(void)
{
    u64 md = 0, want = 0x1234UL, pm = 1UL;

    __asm__ volatile("msr mdscr_el1, %0" :: "r"(want));
    __asm__ volatile("mrs %0, mdscr_el1" : "=r"(md));
    __asm__ volatile("mrs %0, pmcr_el0" : "=r"(pm));
    if (md == want)
        rt_puts("dbg: mdscr trapped (per-vm emu live)\n");
    else
        rt_puts("dbg: mdscr quiescent (tcg stub, no trap)\n");
    if (pm == 0)
        rt_puts("dbg: pmu raz (tpm trap live)\n");
    else
        rt_puts("dbg: pmu id readable (tcg, counters inert)\n");
    rt_puts_u64("dbg: probe mdscr=", md, " pmcr=");
    rt_puts_hex("", pm, "\n");
}

static u64 psci_call(u64 fn, u64 a1)
{
    register u64 x0 __asm__("x0") = fn;
    register u64 x1 __asm__("x1") = a1;

    __asm__ volatile("hvc #0"
                     : "+r"(x0)
                     : "r"(x1)
                     : "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9",
                       "x10", "x11", "x12", "x13", "x14", "x15", "x16",
                       "x17", "memory");
    return x0;
}

void k_pscidemo(void)
{
    u64 r0, r1, rbad;

    r0 = psci_call(0x84000004UL, 0x80000000UL);
    r1 = psci_call(0x84000004UL, 0x80000001UL);
    rbad = psci_call(0x84000004UL, 0x8000000FUL);
    rt_puts_u64("psci: aff vcpu0=", r0, " vcpu1=");
    rt_puts_u64("", r1, " invalid=");
    rt_puts_u64("", rbad, "\n");
}

void k_pscioff(void)
{
    rt_puts("psci: powering off\n");
    psci_call(0x84000008UL, 0);
    rt_puts("psci: off returned?!\n");
}

void k_pscireset(void)
{
    rt_puts("psci: resetting\n");
    psci_call(0x84000009UL, 0);
    rt_puts("psci: reset returned?!\n");
}
