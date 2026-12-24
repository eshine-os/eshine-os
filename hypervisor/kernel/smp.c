/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "arch/arm64/include/mm.h"
#include "drivers/include/gicv3.h"
#include "drivers/include/timer.h"
#include "kernel/include/console.h"
#include "kernel/include/util.h"
#include "kernel/include/sched.h"
#include "kernel/include/types.h"

extern char el2_vector_table[];

void secondary_main(u32 cpu)
{
    __asm__ volatile("msr cntvoff_el2, xzr");
    __asm__ volatile("isb");
    __asm__ volatile("msr vbar_el2, %0" :: "r"((u64)&el2_vector_table));
    __asm__ volatile("isb");
    el2_mmu_init();
    gicv3_secondary_init(cpu);
    timer_init();
    {
        char rep[32];
        unsigned int r = 0, i;
        u32 v = cpu;

        rep[r++] = 'c'; rep[r++] = 'p'; rep[r++] = 'u';
        for (i = 0; i < 3 && (v >> (8 * (2 - i))) == 0; i++)
            ;
        for (; i < 3; i++)
            rep[r++] = (char)('0' + ((v >> (8 * (2 - i))) & 0xFu));
        for (i = 0; i < 23; i++)
            rep[r++] = ": online (psci cpu_on)\n"[i];
        rep[r] = '\0';
        console_puts(rep);
    }
    /* Signal readiness only after the secondary has printed its banner. */
    __atomic_store_n(&sched_cpu_up[cpu], 1UL, __ATOMIC_RELEASE);
    __asm__ volatile("msr daifclr, #2");
    pump_cpu(cpu);
}
