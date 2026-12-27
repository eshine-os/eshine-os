/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "arch/arm64/include/mm.h"
#include "drivers/include/gicv3.h"
#include "kernel/include/obs.h"
#include "kernel/include/resource_policy.h"
#include "kernel/include/util.h"
#include "kernel/include/vcpu.h"

struct vcpu *cur_vcpus[PLAT_HOST_CPUS];

u64 excp_stacks[PLAT_HOST_CPUS][EL2_EXCP_STACK_SIZE / sizeof(u64)] __attribute__((aligned(16)));

_Static_assert(sizeof(cur_vcpus[0]) == (1U << EL2_VCPU_PTR_SHIFT), "vCPU pointer stride");
_Static_assert(sizeof(excp_stacks[0]) == EL2_EXCP_STACK_SIZE, "exception stack stride");

#define HCR_RW  (1UL << 31)
#define HCR_TSC (1UL << 19)
#define HCR_TWI (1UL << 13)
#define HCR_AMO (1UL << 5)
#define HCR_IMO (1UL << 4)
#define HCR_VM  (1UL << 0)
#define HCR_GUEST (HCR_RW | HCR_TSC | HCR_TWI | HCR_AMO | HCR_IMO | HCR_VM)

_Static_assert((CPTR_EL2_GUEST & (CPTR_EL2_TZ | CPTR_EL2_TTA)) ==
                   (CPTR_EL2_TZ | CPTR_EL2_TTA) &&
                   (CPTR_EL2_GUEST & (CPTR_EL2_TFP | CPTR_EL2_TCPAC)) == 0UL,
               "CPTR_EL2_GUEST must trap SVE/Trace and allow FP/SIMD and CPACR_EL1");
_Static_assert((MDCR_EL2_GUEST & MDCR_EL2_TDA) != 0UL &&
                   (MDCR_EL2_GUEST & MDCR_EL2_HPMN_MASK) == 0UL,
               "MDCR_EL2_GUEST must trap debug and reserve zero guest PMU counters");

void vcpu_init(void)
{
    __asm__ volatile("msr cptr_el2, %0\n\tisb" :: "r"(CPTR_EL2_GUEST));
}

u64 vcpu_run(struct vcpu *v, u64 vttbr, u64 vtcr)
{
    cur_vcpu = v;

    /*
     * Preserve guest stage-1 state across exits. Linux enables its own MMU.
     */
    __asm__ volatile("msr vtcr_el2, %0" :: "r"(vtcr));
    __asm__ volatile("msr vttbr_el2, %0" :: "r"(vttbr));
    __asm__ volatile("msr hcr_el2, %0" :: "r"(HCR_GUEST));
    __asm__ volatile("msr cptr_el2, %0" :: "r"(CPTR_EL2_GUEST));
    __asm__ volatile("msr mdcr_el2, %0" :: "r"(MDCR_EL2_GUEST));
    __asm__ volatile("isb");

    vcpu_enter_guest(v);
    return v->exit_reason;
}

void vcpu_exit(void)
{
    vgic_mi_disarm();
    __asm__ volatile("msr hcr_el2, %0" :: "r"(HCR_EL2_HOST));
    __asm__ volatile("msr mdcr_el2, xzr");
    __asm__ volatile("msr vttbr_el2, xzr");
    __asm__ volatile("msr daifclr, #2");
    vcpu_return_host(cur_vcpu);
}

/* The host has already cleared VTTBR. Select the drained VMID explicitly. */
void vcpu_flush_tables(u64 target)
{
    u64 saved, daif;

    if (target == 0UL)
        return;

    __asm__ volatile("mrs %0, daif\n\tmsr daifset, #2" : "=r"(daif) :: "memory");
    __asm__ volatile("mrs %0, vttbr_el2\n\t"
                     "msr vttbr_el2, %1\n\tisb\n\tdsb ishst\n\t"
                     "tlbi vmalls12e1is\n\tdsb ish\n\tisb\n\t"
                     "msr vttbr_el2, %0\n\tisb"
                     : "=&r"(saved) : "r"(target) : "memory");
    __asm__ volatile("msr daif, %0" :: "r"(daif) : "memory");
    obs_count_tlbi_flush();
}

void fpsimd_save(struct vcpu *v)
{
    u64 *p = v->q;
    u64 fpcr, fpsr;

    __asm__ volatile(
        "stp q0,  q1,  [%0], #32\n\t"
        "stp q2,  q3,  [%0], #32\n\t"
        "stp q4,  q5,  [%0], #32\n\t"
        "stp q6,  q7,  [%0], #32\n\t"
        "stp q8,  q9,  [%0], #32\n\t"
        "stp q10, q11, [%0], #32\n\t"
        "stp q12, q13, [%0], #32\n\t"
        "stp q14, q15, [%0], #32\n\t"
        "stp q16, q17, [%0], #32\n\t"
        "stp q18, q19, [%0], #32\n\t"
        "stp q20, q21, [%0], #32\n\t"
        "stp q22, q23, [%0], #32\n\t"
        "stp q24, q25, [%0], #32\n\t"
        "stp q26, q27, [%0], #32\n\t"
        "stp q28, q29, [%0], #32\n\t"
        "stp q30, q31, [%0], #32\n\t"
        "mrs %1, fpcr\n\t"
        "mrs %2, fpsr\n\t"
        : "+r"(p), "=r"(fpcr), "=r"(fpsr) :: "memory");
    v->fpcr = fpcr;
    v->fpsr = fpsr;
}

void fpsimd_load(struct vcpu *v)
{
    u64 *p = v->q;

    __asm__ volatile(
        "ldp q0,  q1,  [%0], #32\n\t"
        "ldp q2,  q3,  [%0], #32\n\t"
        "ldp q4,  q5,  [%0], #32\n\t"
        "ldp q6,  q7,  [%0], #32\n\t"
        "ldp q8,  q9,  [%0], #32\n\t"
        "ldp q10, q11, [%0], #32\n\t"
        "ldp q12, q13, [%0], #32\n\t"
        "ldp q14, q15, [%0], #32\n\t"
        "ldp q16, q17, [%0], #32\n\t"
        "ldp q18, q19, [%0], #32\n\t"
        "ldp q20, q21, [%0], #32\n\t"
        "ldp q22, q23, [%0], #32\n\t"
        "ldp q24, q25, [%0], #32\n\t"
        "ldp q26, q27, [%0], #32\n\t"
        "ldp q28, q29, [%0], #32\n\t"
        "ldp q30, q31, [%0], #32\n\t"
        "msr fpcr, %1\n\t"
        "msr fpsr, %2\n\t"
        : "+r"(p)
        : "r"(v->fpcr), "r"(v->fpsr) : "memory");
}

void vcpu_sysregs_load(const struct vcpu *v)
{
    __asm__ volatile("msr vmpidr_el2, %0" :: "r"(0x80000000UL | v->idx));
    __asm__ volatile("msr cntvoff_el2, %0" :: "r"(v->cntvoff_el2));
    __asm__ volatile("msr vbar_el1, %0" :: "r"(v->vbar));
    __asm__ volatile("msr cpacr_el1, %0" :: "r"(v->cpacr));
    __asm__ volatile("msr mair_el1, %0" :: "r"(v->mair_el1));
    __asm__ volatile("msr amair_el1, %0" :: "r"(v->amair_el1));
    __asm__ volatile("msr tcr_el1, %0" :: "r"(v->tcr));
    __asm__ volatile("msr ttbr0_el1, %0" :: "r"(v->ttbr0));
    __asm__ volatile("msr ttbr1_el1, %0" :: "r"(v->ttbr1_el1));
    __asm__ volatile("msr tpidr_el0, %0" :: "r"(v->tpidr_el0));
    __asm__ volatile("msr tpidrro_el0, %0" :: "r"(v->tpidrro_el0));
    __asm__ volatile("msr elr_el1, %0" :: "r"(v->elr_el1));
    __asm__ volatile("msr spsr_el1, %0" :: "r"(v->spsr_el1));
    __asm__ volatile("msr esr_el1, %0" :: "r"(v->esr_el1));
    __asm__ volatile("msr far_el1, %0" :: "r"(v->far_el1));
    __asm__ volatile("msr par_el1, %0" :: "r"(v->par_el1));
    __asm__ volatile("msr cntkctl_el1, %0" :: "r"(v->cntkctl_el1));
    __asm__ volatile("msr contextidr_el1, %0" :: "r"(v->contextidr_el1));
    __asm__ volatile("msr csselr_el1, %0" :: "r"(v->csselr_el1));
    __asm__ volatile("msr afsr0_el1, %0" :: "r"(v->afsr0_el1));
    __asm__ volatile("msr afsr1_el1, %0" :: "r"(v->afsr1_el1));
    __asm__ volatile("msr sctlr_el1, %0" :: "r"(v->sctlr));
    __asm__ volatile("isb");
}

void vcpu_sysregs_save(struct vcpu *v)
{
    __asm__ volatile("mrs %0, sctlr_el1" : "=r"(v->sctlr));
    __asm__ volatile("mrs %0, ttbr0_el1" : "=r"(v->ttbr0));
    __asm__ volatile("mrs %0, ttbr1_el1" : "=r"(v->ttbr1_el1));
    __asm__ volatile("mrs %0, mair_el1" : "=r"(v->mair_el1));
    __asm__ volatile("mrs %0, amair_el1" : "=r"(v->amair_el1));
    __asm__ volatile("mrs %0, tcr_el1" : "=r"(v->tcr));
    __asm__ volatile("mrs %0, vbar_el1" : "=r"(v->vbar));
    __asm__ volatile("mrs %0, cpacr_el1" : "=r"(v->cpacr));
    __asm__ volatile("mrs %0, tpidr_el0" : "=r"(v->tpidr_el0));
    __asm__ volatile("mrs %0, tpidrro_el0" : "=r"(v->tpidrro_el0));
    __asm__ volatile("mrs %0, elr_el1" : "=r"(v->elr_el1));
    __asm__ volatile("mrs %0, spsr_el1" : "=r"(v->spsr_el1));
    __asm__ volatile("mrs %0, esr_el1" : "=r"(v->esr_el1));
    __asm__ volatile("mrs %0, far_el1" : "=r"(v->far_el1));
    __asm__ volatile("mrs %0, par_el1" : "=r"(v->par_el1));
    __asm__ volatile("mrs %0, cntkctl_el1" : "=r"(v->cntkctl_el1));
    __asm__ volatile("mrs %0, contextidr_el1" : "=r"(v->contextidr_el1));
    __asm__ volatile("mrs %0, csselr_el1" : "=r"(v->csselr_el1));
    __asm__ volatile("mrs %0, afsr0_el1" : "=r"(v->afsr0_el1));
    __asm__ volatile("mrs %0, afsr1_el1" : "=r"(v->afsr1_el1));
}

void vcpu_sysregs_reset(struct vcpu *v)
{
    v->vbar = 0UL;
    v->cpacr = 0UL;
    v->sctlr = 0UL;
    v->ttbr0 = 0UL;
    v->tcr = 0UL;
    v->ttbr1_el1 = 0UL;
    v->mair_el1 = 0UL;
    v->amair_el1 = 0UL;
    v->tpidr_el0 = 0UL;
    v->tpidrro_el0 = 0UL;
    v->elr_el1 = 0UL;
    v->spsr_el1 = 0UL;
    v->esr_el1 = 0UL;
    v->far_el1 = 0UL;
    v->par_el1 = 0UL;
    v->cntkctl_el1 = 0UL;
    v->contextidr_el1 = 0UL;
    v->csselr_el1 = 0UL;
    v->afsr0_el1 = 0UL;
    v->afsr1_el1 = 0UL;
    v->cntvoff_el2 = 0UL;
}

void vcpu_scrub_private(struct vcpu *v)
{
    memset(v, 0, sizeof(*v));
    vcpu_sysregs_reset(v);
    vgic_vcpu_reset(v);
    v->psci_state = VCPU_POWER_OFF;
}
