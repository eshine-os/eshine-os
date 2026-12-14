/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_SCHED_H
#define ESHINE_SCHED_H

#include <stdbool.h>

#include "kernel/include/types.h"

struct vcpu;

#define SCHED_QUANTUM_TICKS 1UL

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
