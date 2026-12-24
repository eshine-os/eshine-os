/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "drivers/include/timer.h"
#include "kernel/include/console.h"
#include "kernel/include/obs.h"
#include "kernel/include/spinlock.h"
#include "kernel/include/util.h"
#include "kernel/include/vcpu.h"
#include "kernel/include/vm.h"
#include "platform/platform.h"

struct pcpu_obs {
    u64 phase_ts;
    u64 guest_cycles;
    u64 el2_cycles;
    u64 idle_cycles;
    u64 switches;
    u64 tlbi_switch;
    u64 tlbi_flush;
    u64 wakeups_sent;
    bool phase_inited;
};

struct vcpu_obs {
    unsigned long lock;
    u64 guest_cycles;
    u64 ready_wait_cycles;
    u64 ready_wait_max_cycles;
    u64 ready_wait_samples;
    u64 ready_since;
    u64 exits;
    u64 wakeups_recv;
    u64 budget_exhausted;
};

static struct pcpu_obs pcpu_stats[PLAT_HOST_CPUS];
static struct vcpu_obs vcpu_stats[ESHINE_MAX_VMS][ESHINE_MAX_VCPUS];

static void putdec64(u64 v)
{
    char buf[21];
    unsigned int i = 0;

    if (v == 0UL) {
        console_putc('0');
        return;
    }
    while (v != 0UL) {
        buf[i++] = (char)('0' + (v % 10UL));
        v /= 10UL;
    }
    while (i > 0)
        console_putc(buf[--i]);
}

static inline void add_relaxed(u64 *slot, u64 delta)
{
    u64 val = __atomic_load_n(slot, __ATOMIC_RELAXED);

    __atomic_store_n(slot, val + delta, __ATOMIC_RELAXED);
}

void obs_cpu_init(u32 cpu)
{
    struct pcpu_obs *p;

    if (cpu >= PLAT_HOST_CPUS)
        return;
    p = &pcpu_stats[cpu];
    p->phase_ts = timer_now_cycles();
    p->guest_cycles = 0UL;
    p->el2_cycles = 0UL;
    p->idle_cycles = 0UL;
    p->switches = 0UL;
    p->tlbi_switch = 0UL;
    p->tlbi_flush = 0UL;
    p->wakeups_sent = 0UL;
    p->phase_inited = true;
}

void obs_vcpu_reset_vm(u32 id)
{
    u32 vi;

    if (id >= ESHINE_MAX_VMS)
        return;
    for (vi = 0; vi < ESHINE_MAX_VCPUS; vi++) {
        struct vcpu_obs *v = &vcpu_stats[id][vi];
        u64 flags = el2_spin_acquire(&v->lock, true, false);

        v->guest_cycles = 0UL;
        v->ready_wait_cycles = 0UL;
        v->ready_wait_max_cycles = 0UL;
        v->ready_wait_samples = 0UL;
        v->ready_since = 0UL;
        v->exits = 0UL;
        v->wakeups_recv = 0UL;
        v->budget_exhausted = 0UL;
        el2_spin_release(&v->lock, flags, false);
    }
}

void obs_vcpu_mark_ready(u32 id, u32 vi, bool wakeup)
{
    struct vcpu_obs *v;
    u64 flags;

    if (id >= ESHINE_MAX_VMS || vi >= ESHINE_MAX_VCPUS)
        return;
    v = &vcpu_stats[id][vi];
    flags = el2_spin_acquire(&v->lock, true, false);
    if (v->ready_since == 0UL)
        v->ready_since = timer_now_cycles();
    if (wakeup)
        v->wakeups_recv++;
    el2_spin_release(&v->lock, flags, false);
}

void obs_vcpu_park(u32 id, u32 vi)
{
    struct vcpu_obs *v;
    u64 flags;

    if (id >= ESHINE_MAX_VMS || vi >= ESHINE_MAX_VCPUS)
        return;
    v = &vcpu_stats[id][vi];
    flags = el2_spin_acquire(&v->lock, true, false);
    v->ready_since = 0UL;
    el2_spin_release(&v->lock, flags, false);
}

void obs_enter_guest(u32 cpu, u32 id, u32 vi)
{
    u64 now = timer_now_cycles();

    if (cpu < PLAT_HOST_CPUS) {
        struct pcpu_obs *p = &pcpu_stats[cpu];

        if (p->phase_inited && now >= p->phase_ts)
            add_relaxed(&p->el2_cycles, now - p->phase_ts);
        p->phase_ts = now;
        p->phase_inited = true;
        add_relaxed(&p->switches, 1UL);
    }
    if (id < ESHINE_MAX_VMS && vi < ESHINE_MAX_VCPUS) {
        struct vcpu_obs *v = &vcpu_stats[id][vi];
        u64 flags = el2_spin_acquire(&v->lock, true, false);
        u64 since = v->ready_since;

        v->ready_since = 0UL;
        if (since != 0UL && now >= since) {
            u64 delta = now - since;

            v->ready_wait_cycles += delta;
            v->ready_wait_samples++;
            if (delta > v->ready_wait_max_cycles)
                v->ready_wait_max_cycles = delta;
        }
        el2_spin_release(&v->lock, flags, false);
    }
}

void obs_leave_guest(u32 cpu, u32 id, u32 vi)
{
    u64 now = timer_now_cycles();
    u64 delta = 0UL;

    if (cpu < PLAT_HOST_CPUS) {
        struct pcpu_obs *p = &pcpu_stats[cpu];

        if (p->phase_inited && now >= p->phase_ts) {
            delta = now - p->phase_ts;
            add_relaxed(&p->guest_cycles, delta);
        }
        p->phase_ts = now;
        p->phase_inited = true;
    }
    if (id < ESHINE_MAX_VMS && vi < ESHINE_MAX_VCPUS) {
        struct vcpu_obs *v = &vcpu_stats[id][vi];
        u64 flags = el2_spin_acquire(&v->lock, true, false);

        v->guest_cycles += delta;
        v->exits++;
        el2_spin_release(&v->lock, flags, false);
    }
}

void obs_enter_idle(u32 cpu)
{
    struct pcpu_obs *p;
    u64 now;

    if (cpu >= PLAT_HOST_CPUS)
        return;
    p = &pcpu_stats[cpu];
    now = timer_now_cycles();
    if (p->phase_inited && now >= p->phase_ts)
        add_relaxed(&p->el2_cycles, now - p->phase_ts);
    p->phase_ts = now;
    p->phase_inited = true;
}

void obs_leave_idle(u32 cpu)
{
    struct pcpu_obs *p;
    u64 now;

    if (cpu >= PLAT_HOST_CPUS)
        return;
    p = &pcpu_stats[cpu];
    now = timer_now_cycles();
    if (p->phase_inited && now >= p->phase_ts)
        add_relaxed(&p->idle_cycles, now - p->phase_ts);
    p->phase_ts = now;
    p->phase_inited = true;
}

void obs_count_tlbi_switch(u32 cpu)
{
    if (cpu < PLAT_HOST_CPUS)
        add_relaxed(&pcpu_stats[cpu].tlbi_switch, 1UL);
}

void obs_count_tlbi_flush(void)
{
    u32 cpu = cpu_id();

    if (cpu < PLAT_HOST_CPUS)
        add_relaxed(&pcpu_stats[cpu].tlbi_flush, 1UL);
}

void obs_count_wakeup_sent(u32 cpu)
{
    if (cpu < PLAT_HOST_CPUS)
        add_relaxed(&pcpu_stats[cpu].wakeups_sent, 1UL);
}

void obs_count_budget_exhausted(u32 id)
{
    struct vcpu_obs *v;
    u64 flags;
    u32 vi, target = 0U;

    if (id >= ESHINE_MAX_VMS)
        return;
    for (vi = 0; vi < ESHINE_MAX_VCPUS; vi++) {
        if (vm_host_cpu(id, vi) == cpu_id()) {
            target = vi;
            break;
        }
    }
    v = &vcpu_stats[id][target];
    flags = el2_spin_acquire(&v->lock, true, false);
    v->budget_exhausted++;
    el2_spin_release(&v->lock, flags, false);
}

void obs_dump(void)
{
    u64 hz = 0UL;
    u32 cpu, id, vi;

    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(hz));
    console_lock();
    console_puts("obs: cntfrq=");
    putdec64(hz);
    console_puts(" Hz\n");
    for (cpu = 0; cpu < PLAT_HOST_CPUS; cpu++) {
        struct pcpu_obs *p = &pcpu_stats[cpu];

        console_puts("pcpu");
        util_putdec(cpu);
        console_puts(": guest=");
        putdec64(__atomic_load_n(&p->guest_cycles, __ATOMIC_RELAXED));
        console_puts(" el2=");
        putdec64(__atomic_load_n(&p->el2_cycles, __ATOMIC_RELAXED));
        console_puts(" idle=");
        putdec64(__atomic_load_n(&p->idle_cycles, __ATOMIC_RELAXED));
        console_puts(" sw=");
        putdec64(__atomic_load_n(&p->switches, __ATOMIC_RELAXED));
        console_puts(" tlbi_sw=");
        putdec64(__atomic_load_n(&p->tlbi_switch, __ATOMIC_RELAXED));
        console_puts(" tlbi_fl=");
        putdec64(__atomic_load_n(&p->tlbi_flush, __ATOMIC_RELAXED));
        console_puts(" wake_tx=");
        putdec64(__atomic_load_n(&p->wakeups_sent, __ATOMIC_RELAXED));
        console_putc('\n');
    }
    for (id = 0; id < ESHINE_MAX_VMS; id++) {
        u32 nvc = vm_vcpu_count(id);

        for (vi = 0; vi < nvc; vi++) {
            struct vcpu_obs *v = &vcpu_stats[id][vi];
            u64 flags = el2_spin_acquire(&v->lock, true, false);
            u64 guest = v->guest_cycles;
            u64 rwait = v->ready_wait_cycles;
            u64 rwait_max = v->ready_wait_max_cycles;
            u64 rwait_n = v->ready_wait_samples;
            u64 exits = v->exits;
            u64 wake_rx = v->wakeups_recv;
            u64 bgt_exh = v->budget_exhausted;

            el2_spin_release(&v->lock, flags, false);
            console_puts("vm");
            util_putdec(id);
            console_puts(".v");
            util_putdec(vi);
            console_puts(": guest=");
            putdec64(guest);
            console_puts(" rwait=");
            putdec64(rwait);
            console_puts(" rwait_max=");
            putdec64(rwait_max);
            console_puts(" rwait_n=");
            putdec64(rwait_n);
            console_puts(" exits=");
            putdec64(exits);
            console_puts(" wake_rx=");
            putdec64(wake_rx);
            console_puts(" bgt_exh=");
            putdec64(bgt_exh);
            console_putc('\n');
        }
    }
    console_unlock();
}
