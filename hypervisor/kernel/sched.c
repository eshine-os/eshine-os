/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "drivers/include/timer.h"
#include "kernel/include/sched.h"
#include "kernel/include/vcpu.h"
#include "kernel/include/vm.h"

_Static_assert(SCHED_MAJOR_FRAME_TICKS >= 2UL,
               "Major frame must span at least 2 host ticks");
_Static_assert(SCHED_QUANTUM_TICKS >= 1UL,
               "Quantum must span at least 1 host tick");

/*
 * Static FRT budget shares (% of Major Frame per VM):
 *   VM0 (RTOS):  50%  \ shared on pCPU0 -> 90% total, 10% host EL2 headroom
 *   VM1 (guest): 40%  /
 *   VM2 (Linux): 90%    dedicated on pCPU1 + pCPU2
 */
static const u32 vm_budget_pct[ESHINE_MAX_VMS] = { 50U, 40U, 90U };

struct vm_frt {
    unsigned long lock;
    u64 budget_ticks;
    u64 budget_cycles;
    u64 used_ticks;
    u64 used_cycles;
    u64 last_used_cycles;
    u64 throttled;
    u64 frame_id;
    bool throttled_frame;
};

static struct vm_frt vm_frt[ESHINE_MAX_VMS];
static u64 cpu_acct_start[4];
static u32 cpu_acct_vmid[4];
static bool cpu_acct_active[4];

unsigned long sched_preempts;
struct vcpu *sched_console_owner;
volatile unsigned long sched_vtimer_recall[4];
unsigned long sched_vtimer_last[4];

volatile unsigned long sched_cpu_up[4];

static u64 frt_lock(u32 id)
{
    u64 flags, old;
    u32 failed;
    unsigned long *lock = &vm_frt[id].lock;

    __asm__ volatile("mrs %0, daif\n\tmsr daifset, #2" : "=r"(flags) :: "memory");
    for (;;) {
        __asm__ volatile("ldaxr %0, [%1]" : "=r"(old) : "r"(lock) : "memory");
        if (old) {
            __asm__ volatile("yield");
            continue;
        }
        __asm__ volatile("stxr %w0, %2, [%1]"
                         : "=&r"(failed)
                         : "r"(lock), "r"(1UL) : "memory");
        if (!failed)
            return flags;
    }
}

static void frt_unlock(u32 id, u64 flags)
{
    __asm__ volatile("stlr xzr, [%0]\n\tmsr daif, %1"
                     :: "r"(&vm_frt[id].lock), "r"(flags) : "memory");
}

static void frt_sync_frame_locked(struct vm_frt *f, u64 cur_frame)
{
    if (cur_frame == f->frame_id)
        return;
    if (cur_frame == f->frame_id + 1UL)
        f->last_used_cycles = f->used_cycles;
    else
        f->last_used_cycles = 0UL;
    f->frame_id = cur_frame;
    f->used_ticks = 0UL;
    f->used_cycles = 0UL;
    f->throttled_frame = false;
}

void sched_frt_init(void)
{
    u64 tick_cyc = timer_tick_cycles();
    u64 frame_cyc = tick_cyc * SCHED_MAJOR_FRAME_TICKS;
    u64 now = timer_now_cycles();
    u64 cur_frame = frame_cyc ? (now / frame_cyc) : 0UL;
    u32 id;

    for (id = 0; id < ESHINE_MAX_VMS; id++) {
        struct vm_frt *f = &vm_frt[id];
        u64 bt = (SCHED_MAJOR_FRAME_TICKS * (u64)vm_budget_pct[id]) / 100UL;

        if (bt == 0UL)
            bt = 1UL;
        f->lock = 0UL;
        f->budget_ticks = bt;
        f->budget_cycles = bt * tick_cyc;
        f->used_ticks = 0UL;
        f->used_cycles = 0UL;
        f->last_used_cycles = 0UL;
        f->throttled = 0UL;
        f->frame_id = cur_frame;
        f->throttled_frame = false;
    }
    for (id = 0; id < 4U; id++) {
        cpu_acct_start[id] = 0UL;
        cpu_acct_vmid[id] = 0U;
        cpu_acct_active[id] = false;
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
    f = &vm_frt[id];
    flags = frt_lock(id);
    f->used_ticks = 0UL;
    f->used_cycles = 0UL;
    f->last_used_cycles = 0UL;
    f->throttled = 0UL;
    f->frame_id = cur_frame;
    f->throttled_frame = false;
    frt_unlock(id, flags);
}

bool sched_frt_admit(u32 id, u64 *rem_ticks)
{
    u64 tick_cyc, frame_cyc, now, cur_frame, flags;
    struct vm_frt *f;
    bool ok;

    if (id >= ESHINE_MAX_VMS)
        return false;
    tick_cyc = timer_tick_cycles();
    frame_cyc = tick_cyc * SCHED_MAJOR_FRAME_TICKS;
    if (!tick_cyc || !frame_cyc) {
        if (rem_ticks)
            *rem_ticks = SCHED_QUANTUM_TICKS;
        return true;
    }
    f = &vm_frt[id];
    flags = frt_lock(id);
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
    frt_unlock(id, flags);
    return ok;
}

void sched_frt_enter(u32 id)
{
    u32 cpu = cpu_id();

    if (cpu >= 4U || id >= ESHINE_MAX_VMS)
        return;
    cpu_acct_vmid[cpu] = id;
    cpu_acct_start[cpu] = timer_now_cycles();
    cpu_acct_active[cpu] = true;
}

static bool frt_account_cpu(u32 cpu, u32 id, bool is_tick, bool leaving)
{
    u64 tick_cyc, frame_cyc, flags, now, start, cur_frame, frame_start;
    u64 delta = 0UL;
    struct vm_frt *f;
    bool exhausted;

    tick_cyc = timer_tick_cycles();
    frame_cyc = tick_cyc * SCHED_MAJOR_FRAME_TICKS;
    f = &vm_frt[id];
    flags = frt_lock(id);
    if (!cpu_acct_active[cpu]) {
        frt_unlock(id, flags);
        return false;
    }
    now = timer_now_cycles();
    start = cpu_acct_start[cpu];
    cpu_acct_start[cpu] = now;
    if (leaving)
        cpu_acct_active[cpu] = false;
    if (!tick_cyc || !frame_cyc) {
        frt_unlock(id, flags);
        return false;
    }
    cur_frame = now / frame_cyc;
    frame_start = cur_frame * frame_cyc;
    if (start < frame_start) {
        /* Attribute pre-boundary cycles to the departing adjacent frame. */
        if (cur_frame == f->frame_id + 1UL) {
            u64 prev_delta = frame_start - start;
            u64 pt;

            f->used_cycles += prev_delta;
            pt = f->used_cycles / tick_cyc;
            if (pt > f->used_ticks)
                f->used_ticks = pt;
        }
        frt_sync_frame_locked(f, cur_frame);
        delta = now - frame_start;
    } else {
        frt_sync_frame_locked(f, cur_frame);
        if (now > start)
            delta = now - start;
    }
    f->used_cycles += delta;
    {
        u64 cyc_ticks = f->used_cycles / tick_cyc;

        if (is_tick && delta >= (tick_cyc >> 1)) {
            u64 next_ticks = f->used_ticks + 1UL;

            f->used_ticks = (cyc_ticks > next_ticks) ? cyc_ticks : next_ticks;
        } else if (cyc_ticks > f->used_ticks) {
            f->used_ticks = cyc_ticks;
        }
    }
    exhausted = (f->used_ticks >= f->budget_ticks ||
                 f->used_cycles >= f->budget_cycles);
    if (exhausted && !f->throttled_frame) {
        f->throttled_frame = true;
        f->throttled++;
    }
    frt_unlock(id, flags);
    return exhausted;
}

bool sched_frt_charge(struct vcpu *v, bool is_tick)
{
    u32 cpu = cpu_id();
    u32 id;

    if (!v || cpu >= 4U || !cpu_acct_active[cpu])
        return false;
    id = cpu_acct_vmid[cpu];
    if (id >= ESHINE_MAX_VMS)
        return false;
    return frt_account_cpu(cpu, id, is_tick, false);
}

void sched_frt_leave(u32 id)
{
    u32 cpu = cpu_id();

    if (cpu >= 4U || id >= ESHINE_MAX_VMS)
        return;
    (void)frt_account_cpu(cpu, id, false, true);
}

void sched_frt_snapshot(u32 id, struct sched_frt_stat *out)
{
    u64 tick_cyc, frame_cyc, flags, now, cur_frame, eff_cyc, pct;
    struct vm_frt *f;

    if (!out)
        return;
    if (id >= ESHINE_MAX_VMS) {
        *out = (struct sched_frt_stat){0};
        return;
    }
    tick_cyc = timer_tick_cycles();
    frame_cyc = tick_cyc * SCHED_MAJOR_FRAME_TICKS;
    f = &vm_frt[id];
    flags = frt_lock(id);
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
    frt_unlock(id, flags);
}

void sched_poke_cpu1(void)
{
    __asm__ volatile("sev");
}

void sched_poke_cpu2(void)
{
    __asm__ volatile("sev");
}

void sched_poke_cpu3(void)
{
    __asm__ volatile("sev");
}

/* SEV wakes all CPUs. Only the target should consume the request. */
void sched_poke_cpu(u32 cpu)
{
    if (cpu == 1UL)
        sched_poke_cpu1();
    else if (cpu == 2UL)
        sched_poke_cpu2();
    else if (cpu == 3UL)
        sched_poke_cpu3();
}
