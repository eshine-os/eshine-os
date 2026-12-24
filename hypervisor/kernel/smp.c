/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "arch/arm64/include/mm.h"
#include "drivers/include/gicv3.h"
#include "drivers/include/timer.h"
#include "kernel/include/console.h"
#include "kernel/include/obs.h"
#include "kernel/include/util.h"
#include "kernel/include/sched.h"
#include "kernel/include/types.h"
#include "platform/platform.h"

extern char el2_vector_table[];

void secondary_main(u32 cpu)
{
    __asm__ volatile("msr cntvoff_el2, xzr");
    __asm__ volatile("isb");
    __asm__ volatile("msr vbar_el2, %0" :: "r"((u64)&el2_vector_table));
    __asm__ volatile("isb");
    el2_mmu_init();
    gicv3_secondary_init(cpu);
    /* Static pinning: unassigned CPUs need no periodic scheduling tick. */
    const int assigned = (PLAT_GUEST_CPU_MASK & (1UL << cpu)) != 0;
    if (assigned)
        timer_init();
    obs_cpu_init(cpu);
    {
        char rep[48] = "cpu";
        const char *status = assigned ? ": online (psci cpu_on)\n"
                                      : ": online (psci cpu_on) idle\n";
        unsigned int r = 3;

        if (cpu >= 10U)
            rep[r++] = (char)('0' + cpu / 10U);
        rep[r++] = (char)('0' + cpu % 10U);
        while (*status)
            rep[r++] = *status++;
        rep[r] = '\0';
        console_puts(rep);
    }
    /* Signal readiness only after the secondary has printed its banner. */
    __atomic_store_n(&sched_cpu_up[cpu], 1UL, __ATOMIC_RELEASE);
    __asm__ volatile("msr daifclr, #2");
    if (assigned)
        pump_cpu(cpu);
    for (;;)
        __asm__ volatile("wfi");
}
