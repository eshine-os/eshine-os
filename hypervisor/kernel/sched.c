/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "kernel/include/sched.h"

unsigned long sched_preempts;
struct vcpu *sched_console_owner;
volatile unsigned long sched_vtimer_recall[4];
unsigned long sched_vtimer_last[4];

volatile unsigned long sched_cpu_up[4];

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
