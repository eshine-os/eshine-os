/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#if defined(ESHINE_IO_TEST) || defined(ESHINE_IO_LINUX)
#include "io/io.h"
#endif
#include "arch/arm64/include/mm.h"
#include "drivers/include/gicv3.h"
#include "drivers/include/timer.h"
#include "kernel/include/console.h"
#include "kernel/include/elog.h"
#include "kernel/include/obs.h"
#include "kernel/include/sched.h"
#include "kernel/include/shell.h"
#include "kernel/include/vcpu.h"
#include "kernel/include/version.h"
#include "eshine_log.h"

LOG_MODULE_REGISTER("boot");

/* Read by both EL2 entries before BSS or a stack is available. */
const unsigned long host_mpidr[PLAT_HOST_CPUS] = { PLAT_MPIDRS };

static void psci_cpu_on(u64 mpidr, u64 ctx, u64 *ret)
{
    u64 entry;

    __asm__ volatile("ldr %0, =secondary_entry" : "=r"(entry));
    __asm__ volatile(
        "mov x0, %1\n\t"
        "mov x1, %2\n\t"
        "mov x2, %3\n\t"
        "mov x3, %4\n\t"
        "smc #0\n\t"
        "mov %0, x0"
        : "=r"(*ret)
        : "r"(0xc4000003UL), "r"(mpidr), "r"(entry), "r"(ctx)
        : "x0", "x1", "x2", "x3");
}

static void smp_boot_secondary(u64 cpu)
{
    u64 ret = 0xdeadbeef;

    psci_cpu_on(host_mpidr[cpu], cpu, &ret);
    {
        char rep[48];
        unsigned int r = 0, i;
        static const char head[] = "psci cpu_on (";
        static const char mid[] = ") -> ";
        const char hx[] = "0123456789abcdef";
        u64 v = ret;

        for (i = 0; i < sizeof(head) - 1; i++)
            rep[r++] = head[i];
        if (cpu >= 10UL)
            rep[r++] = (char)('0' + cpu / 10UL);
        rep[r++] = (char)('0' + cpu % 10UL);
        for (i = 0; i < sizeof(mid) - 1; i++)
            rep[r++] = mid[i];
        for (i = 0; i < 16; i++)
            rep[r++] = hx[(v >> (60 - 4 * i)) & 0xFu];
        rep[r++] = '\n';
        rep[r] = '\0';
        console_puts(rep);
    }
}

static u64 online_mask(void)
{
    u64 mask = 0;

    for (u32 cpu = 0; cpu < PLAT_HOST_CPUS; cpu++)
        if (__atomic_load_n(&sched_cpu_up[cpu], __ATOMIC_ACQUIRE))
            mask |= 1UL << cpu;
    return mask;
}

void main(void)
{
    el2_mmu_init();
    console_init();
    gicv3_init();
    timer_init();
    obs_cpu_init(0U);
    sched_frt_init();
    vcpu_init();
#ifdef ESHINE_IO_LINUX
    io_linux_init();
#elif defined(ESHINE_IO_TEST)
    io_test();
#endif
    console_puts("\n" ESHINE_BANNER "\n");
    LOG_INF("log core up, mods=%u\n", elog_mod_count());
    __asm__ volatile("msr daifclr, #2");
    __atomic_store_n(&sched_cpu_up[PLAT_BOOT_CPU], 1UL, __ATOMIC_RELEASE);
    for (u32 cpu = 0; cpu < PLAT_HOST_CPUS; cpu++)
        if (cpu != PLAT_BOOT_CPU && (PLAT_ONLINE_MASK & (1UL << cpu)))
            smp_boot_secondary(cpu);
    {
        /* Bound the wait so a failed secondary cannot stall boot. */
        u64 t0, hz;

        __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(hz));
        __asm__ volatile("mrs %0, cntvct_el0" : "=r"(t0));
        while (online_mask() != PLAT_ONLINE_MASK) {
            u64 now;

            __asm__ volatile("mrs %0, cntvct_el0" : "=r"(now));
            if (now - t0 > hz / 2)
                break;
        }
    }
    if (online_mask() != PLAT_ONLINE_MASK)
        console_puts("SMP: incomplete host CPU set, check PSCI and GICR\n");
    shell_run();
}
