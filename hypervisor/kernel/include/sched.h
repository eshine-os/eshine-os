/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_SCHED_H
#define ESHINE_SCHED_H

#include <stdbool.h>

#include "kernel/include/types.h"
#include "platform/platform.h"

struct vcpu;

/*
 * Major Frame FRT static partition parameters (millisecond-derived so
 * scheduling periods stay invariant across platform host tick rates).
 */
#define SCHED_MAJOR_FRAME_MS    100UL
#define SCHED_MAJOR_FRAME_TICKS ((SCHED_MAJOR_FRAME_MS * PLAT_HOST_TICK_HZ) / 1000UL)
#define SCHED_QUANTUM_MS        20UL
#define SCHED_QUANTUM_TICKS     ((SCHED_QUANTUM_MS * PLAT_HOST_TICK_HZ) / 1000UL)

struct sched_frt_stat {
    u64 frame_id;
    u64 budget_cycles;
    u64 used_cycles;
    u64 remaining_cycles;
    u64 budget_ticks;
    u64 used_ticks;
    u64 throttled;
    u32 load_pct;
    bool throttled_frame;
};

void sched_frt_init(void);
void sched_frt_reset_vm(u32 id);
bool sched_frt_admit(u32 id, u64 *rem_ticks);
void sched_frt_enter(u32 id);
bool sched_frt_charge(struct vcpu *v, bool is_tick);
void sched_frt_leave(u32 id);
void sched_frt_snapshot(u32 id, struct sched_frt_stat *out);

/* el2_irq_guest returns the preemption decision for this IRQ only. */
u64 el2_irq_guest(void);

bool sched_pump(void);

extern unsigned long sched_preempts;
extern struct vcpu *sched_console_owner;

extern volatile unsigned long sched_vtimer_recall[4];
extern unsigned long sched_vtimer_last[4];

/* SEV can arrive before WFE. Recheck the condition after each wake. */
void sched_poke_cpu1(void);
void sched_poke_cpu2(void);
void sched_poke_cpu3(void);
void sched_poke_cpu(u32 cpu);
extern volatile unsigned long sched_cpu_up[4];

void pump_cpu(u32 cpu) __attribute__((noreturn));

u32 sched_vtimer_sweep(void);

#endif /* ESHINE_SCHED_H */
