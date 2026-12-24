/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "kernel/include/frt_acct.h"
#include "kernel/include/obs.h"
#include "kernel/include/spinlock.h"
#include "drivers/include/gicv3.h"
#include "drivers/include/timer.h"
#include "kernel/include/sched.h"
#include "kernel/include/vcpu.h"
#include "kernel/include/vm.h"

_Static_assert(SCHED_MAJOR_FRAME_TICKS >= 2UL,
               "Major frame must span at least 2 host ticks");
_Static_assert(SCHED_QUANTUM_TICKS >= 1UL,
               "Quantum must span at least 1 host tick");

#define ACCOUNT_SLOTS (PLAT_PER_VCPU ? ESHINE_MAX_VCPUS : 1)
static const u32 budget_ms[ESHINE_MAX_VMS][ACCOUNT_SLOTS] = PLAT_SCHED_MS;
static struct vm_frt accounts[ESHINE_MAX_VMS][ACCOUNT_SLOTS];

static struct vm_frt *account(u32 id, u32 vi)
{
    return &accounts[id][PLAT_PER_VCPU ? vi : 0];
}

static u64 cpu_acct_start[PLAT_HOST_CPUS];
static u32 cpu_acct_vmid[PLAT_HOST_CPUS];
static struct vm_frt *cpu_account[PLAT_HOST_CPUS];
static bool cpu_acct_active[PLAT_HOST_CPUS];

unsigned long sched_preempts;
struct vcpu *sched_console_owner;
volatile unsigned long sched_vtimer_recall[PLAT_HOST_CPUS];
volatile unsigned long sched_wake_pending[PLAT_HOST_CPUS];

volatile unsigned long sched_cpu_up[PLAT_HOST_CPUS];

static u64 frt_lock(struct vm_frt *f)
{
    return el2_spin_acquire(&f->lock, true, false);
}

static void frt_unlock(struct vm_frt *f, u64 flags)
{
    el2_spin_release(&f->lock, flags, false);
}

void sched_frt_init(void)
{
    u64 tick_cyc = timer_tick_cycles();
    u64 frame_cyc = tick_cyc * SCHED_MAJOR_FRAME_TICKS;
    u64 now = timer_now_cycles();
    u64 cur_frame = frame_cyc ? (now / frame_cyc) : 0UL;
    u32 id;

    for (id = 0; id < ESHINE_MAX_VMS; id++) {
        for (u32 vi = 0; vi < ACCOUNT_SLOTS; vi++) {
            u64 bt = SCHED_MAJOR_FRAME_TICKS * budget_ms[id][vi] / PLAT_FRAME_MS;

            accounts[id][vi] = (struct vm_frt){
                .budget_ticks = bt, .budget_cycles = bt * tick_cyc,
                .frame_id = cur_frame,
            };
        }
    }
    for (id = 0; id < PLAT_HOST_CPUS; id++) {
        cpu_acct_start[id] = 0UL;
        cpu_account[id] = NULL;
        cpu_acct_active[id] = false;
        sched_wake_pending[id] = 0UL;
    }
    __asm__ volatile("dsb ishst" ::: "memory");
}

void sched_frt_reset_vm(u32 id)
{
    u64 tick_cyc, frame_cyc, cur_frame, flags;
    struct vm_frt *f;

    if (id >= ESHINE_MAX_VMS)
        return;
    tick_cyc = timer_tick_cycles();
    frame_cyc = tick_cyc * SCHED_MAJOR_FRAME_TICKS;
    cur_frame = frame_cyc ? (timer_now_cycles() / frame_cyc) : 0UL;
    for (u32 vi = 0; vi < ACCOUNT_SLOTS; vi++) {
        f = &accounts[id][vi];
        flags = frt_lock(f);
        f->used_ticks = f->used_cycles = f->last_used_cycles = 0UL;
        f->throttled = 0UL;
        f->frame_id = cur_frame;
        f->throttled_frame = false;
        frt_unlock(f, flags);
    }
}

bool sched_frt_admit(u32 id, u32 vi, u64 *rem_ticks)
{
    u64 tick_cyc, frame_cyc, now, cur_frame, flags;
    struct vm_frt *f;
    bool ok;

    if (vi >= vm_vcpu_count(id))
        return false;
    tick_cyc = timer_tick_cycles();
    frame_cyc = tick_cyc * SCHED_MAJOR_FRAME_TICKS;
    if (!account(id, vi)->budget_ticks || !tick_cyc || !frame_cyc) {
        if (rem_ticks)
            *rem_ticks = SCHED_QUANTUM_TICKS;
        return true;
    }
    f = account(id, vi);
    flags = frt_lock(f);
    now = timer_now_cycles();
    cur_frame = now / frame_cyc;
    frt_sync_frame_locked(f, cur_frame);
    if (f->used_ticks >= f->budget_ticks ||
        f->used_cycles >= f->budget_cycles) {
        if (!f->throttled_frame) {
            f->throttled_frame = true;
            f->throttled++;
        }
        ok = false;
    } else {
        u64 rem = f->budget_ticks - f->used_ticks;

        if (rem == 0UL)
            rem = 1UL;
        if (rem_ticks)
            *rem_ticks = rem;
        ok = true;
    }
    frt_unlock(f, flags);
    if (!ok)
        obs_count_budget_exhausted(id);
    return ok;
}

/* The periodic comparator covers longer intervals. Recheck the remaining
 * fraction on entry and after each timer interrupt. */
static void arm_budget(struct vm_frt *f, u64 now)
{
    if (PLAT_PER_VCPU && f->budget_cycles > f->used_cycles)
        timer_request_deadline(now + f->budget_cycles - f->used_cycles);
}

void sched_frt_enter(u32 id, u32 vi)
{
    u32 cpu = cpu_id();

    if (cpu >= PLAT_HOST_CPUS || id >= ESHINE_MAX_VMS)
        return;
    cpu_acct_vmid[cpu] = id;
    cpu_account[cpu] = account(id, vi);
    cpu_acct_start[cpu] = timer_now_cycles();
    cpu_acct_active[cpu] = true;
    if (PLAT_PER_VCPU) {
        struct vm_frt *f = cpu_account[cpu];
        u64 flags = frt_lock(f);

        arm_budget(f, cpu_acct_start[cpu]);
        frt_unlock(f, flags);
    }
}

static bool frt_account_cpu(u32 cpu, u32 id, bool is_tick, bool leaving)
{
    u64 tick_cyc, frame_cyc, flags, now, start;
    struct vm_frt *f;
    bool exhausted;

    tick_cyc = timer_tick_cycles();
    frame_cyc = tick_cyc * SCHED_MAJOR_FRAME_TICKS;
    if (!cpu_acct_active[cpu])
        return false;
    f = cpu_account[cpu];
    flags = frt_lock(f);
    now = timer_now_cycles();
    start = cpu_acct_start[cpu];
    cpu_acct_start[cpu] = now;
    if (leaving)
        cpu_acct_active[cpu] = false;
    exhausted = frt_charge_locked(f, start, now, tick_cyc, frame_cyc, is_tick);
    if (!leaving && !exhausted)
        arm_budget(f, now);
    frt_unlock(f, flags);
    if (exhausted)
        obs_count_budget_exhausted(id);
    return exhausted;
}

bool sched_frt_charge(struct vcpu *v, bool is_tick)
{
    u32 cpu = cpu_id();
    u32 id;

    if (!v || cpu >= PLAT_HOST_CPUS || !cpu_acct_active[cpu])
        return false;
    id = cpu_acct_vmid[cpu];
    if (id >= ESHINE_MAX_VMS)
        return false;
    return frt_account_cpu(cpu, id, is_tick, false);
}

void sched_frt_leave(u32 id)
{
    u32 cpu = cpu_id();

    if (cpu >= PLAT_HOST_CPUS || id >= ESHINE_MAX_VMS)
        return;
    (void)frt_account_cpu(cpu, id, false, true);
}

void sched_frt_snapshot(u32 id, u32 vi, struct sched_frt_stat *out)
{
    u64 tick_cyc, frame_cyc, flags, now, cur_frame, eff_cyc, pct;
    struct vm_frt *f;

    if (!out)
        return;
    if (vi >= vm_vcpu_count(id)) {
        *out = (struct sched_frt_stat){0};
        return;
    }
    tick_cyc = timer_tick_cycles();
    frame_cyc = tick_cyc * SCHED_MAJOR_FRAME_TICKS;
    f = account(id, vi);
    flags = frt_lock(f);
    if (frame_cyc) {
        now = timer_now_cycles();
        cur_frame = now / frame_cyc;
        frt_sync_frame_locked(f, cur_frame);
    }
    out->frame_id = f->frame_id;
    out->budget_cycles = f->budget_cycles;
    out->used_cycles = f->used_cycles;
    out->remaining_cycles = f->used_cycles < f->budget_cycles
                            ? f->budget_cycles - f->used_cycles : 0UL;
    out->budget_ticks = f->budget_ticks;
    out->used_ticks = f->used_ticks;
    out->throttled = f->throttled;
    out->throttled_frame = f->throttled_frame;
    eff_cyc = (f->used_cycles > f->last_used_cycles) ? f->used_cycles
                                                     : f->last_used_cycles;
    pct = frame_cyc ? ((eff_cyc * 100UL) / frame_cyc) : 0UL;
    if (pct > 100UL)
        pct = 100UL;
    out->load_pct = (u32)pct;
    frt_unlock(f, flags);
}

/* Latch wakeup before sending a directed SGI so WFI cannot miss it. */
void sched_poke_cpu(u32 cpu)
{
    if (cpu < PLAT_HOST_CPUS && cpu != cpu_id()) {
        obs_count_wakeup_sent(cpu_id());
        __atomic_store_n(&sched_wake_pending[cpu], 1UL, __ATOMIC_RELEASE);
        gicv3_send_sgi(cpu, (u32)GIC_SGI_WAKE);
    }
}
