/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_VCPU_H
#define ESHINE_VCPU_H

#include "arch/arm64/include/percpu.h"
#include "platform/platform.h"
#include "drivers/include/vgic.h"
#include "drivers/include/vgic_ctx.h"
#include "kernel/include/psci.h"
#include "kernel/include/types.h"

/*
 * Assembly uses fixed offsets into this frame. Update both entry paths when
 * changing the layout.
 */
struct vcpu {
    u64 gprs[31];
    u64 sp;
    u64 pc;
    u64 pstate;
    struct {
        u64 x19, x20, x21, x22, x23, x24, x25, x26, x27, x28;
        u64 sp;
        u64 lr;
    } host_ctx;
    u64 exit_reason;
    u64 wait_state;
    u64 slice_left;
    u64 wait_reason;
    u64 vtimer_ctl;
    u64 vtimer_cval;
    u64 sp_el0;
    u64 mdscr;
    u64 tpidr_el1;              /* Guest-owned per-CPU data. */
    u64 q[64] __attribute__((aligned(16)));
    u64 fpcr;
    u64 fpsr;
    u64 vbar;
    u64 cpacr;
    u64 sctlr;
    u64 ttbr0;
    u64 tcr;
    u64 lr_vtimer;
    u64 vmcr;
    u64 idx;
    /* Per-vCPU emulated EL1 physical timer (CNTP_*_EL0), past assembly-fixed offsets. */
    u64 cntp_ctl;
    u64 cntp_cval;
    u64 cntp_traps;
    /* Per-vCPU vGIC dynamic LR state and static software overflow queue. */
    volatile u64 vgic_lock;
    u64 vgic_lrs[VGIC_MAX_LRS];
    u64 vgic_pend_q[VGIC_PEND_Q_CAP];
    u16 vgic_pend_head;
    u16 vgic_pend_tail;
    u16 vgic_pend_count;
    u16 vgic_pend_peak;
    u64 vgic_mi_count;
    u64 vgic_overflow_enq;
    u64 vgic_overflow_drop;
    u32 vgic_ap0r[VGIC_MAX_APRS];
    u32 vgic_ap1r[VGIC_MAX_APRS];
    u64 vgic_eoi_count;
    /* Guest EL1/EL0 system registers saved across vCPU switches. */
    u64 ttbr1_el1;
    u64 mair_el1;
    u64 amair_el1;
    u64 tpidr_el0;
    u64 tpidrro_el0;
    u64 elr_el1;
    u64 spsr_el1;
    u64 esr_el1;
    u64 far_el1;
    u64 par_el1;
    u64 cntkctl_el1;
    u64 contextidr_el1;
    u64 csselr_el1;
    u64 afsr0_el1;
    u64 afsr1_el1;
    u64 cntvoff_el2;
    /* Per-vCPU PSCI power state and pending boot parameters (orthogonal to WFI wait_state). */
    u32 psci_state;
    u64 psci_entry;
    u64 psci_ctx_id;
};

/* Offsets consumed by irq_entry.S and vcpu_entry.S. */
#define CHECK_VCPU_OFFSET(field, offset) \
    _Static_assert(__builtin_offsetof(struct vcpu, field) == (offset), \
                   "vcpu." #field " assembly offset mismatch")
CHECK_VCPU_OFFSET(gprs[0], 0);
CHECK_VCPU_OFFSET(gprs[29], 232);
CHECK_VCPU_OFFSET(sp, 248);
CHECK_VCPU_OFFSET(pc, 256);
CHECK_VCPU_OFFSET(pstate, 264);
CHECK_VCPU_OFFSET(host_ctx.x19, 272);
CHECK_VCPU_OFFSET(host_ctx.sp, 352);
CHECK_VCPU_OFFSET(host_ctx.lr, 360);
CHECK_VCPU_OFFSET(sp_el0, 416);
CHECK_VCPU_OFFSET(tpidr_el1, 432);
CHECK_VCPU_OFFSET(idx, 1032);
#undef CHECK_VCPU_OFFSET

_Static_assert(__builtin_offsetof(struct vcpu, cntp_ctl) >
               __builtin_offsetof(struct vcpu, idx),
               "vcpu.cntp_* must remain in the tail past assembly offsets");
_Static_assert(__builtin_offsetof(struct vcpu, vgic_lock) >
               __builtin_offsetof(struct vcpu, cntp_traps),
               "vcpu.vgic_* must remain in the tail past assembly offsets");
_Static_assert((__builtin_offsetof(struct vcpu, vgic_lock) & 7u) == 0u,
               "vcpu.vgic_lock must be 8-byte aligned for 64-bit ldaxr/stxr");

#define VCPU_EXIT   0UL
#define VCPU_YIELD  1UL
#define VCPU_FAULT  2UL
#define VCPU_WAIT   3UL
#define VCPU_RESET  5UL         /* PSCI reset after all vCPUs retire */
#define VCPU_OFF    9UL         /* PSCI CPU_OFF retirement (distinct from HOST_* 6..8) */
#define VCPU_PREEMPT 4UL

void vcpu_init(void);
u64  vcpu_run(struct vcpu *v, u64 vttbr, u64 vtcr);
void vcpu_exit(void) __attribute__((noreturn));
void vcpu_flush_tables(u64 target);

void fpsimd_save(struct vcpu *v);
void fpsimd_load(struct vcpu *v);
void vcpu_sysregs_load(const struct vcpu *v);
void vcpu_sysregs_save(struct vcpu *v);
void vcpu_sysregs_reset(struct vcpu *v);
void vcpu_scrub_private(struct vcpu *v);

void resume_or_preempt(struct vcpu *v) __attribute__((noreturn));
void guest_fault(struct vcpu *v, u64 esr) __attribute__((noreturn));

#define VCPU_WAIT_TIMER 1UL
#define VCPU_WAIT_RX    2UL

void vcpu_enter_guest(struct vcpu *v);
void trap_resume(struct vcpu *v) __attribute__((noreturn));
void vcpu_return_host(struct vcpu *v) __attribute__((noreturn));

extern struct vcpu *cur_vcpus[PLAT_HOST_CPUS];
extern u64 excp_stacks[PLAT_HOST_CPUS][EL2_EXCP_STACK_SIZE / sizeof(u64)];

static inline u32 cpu_id(void)
{
    u64 m;

    __asm__ volatile("mrs %0, tpidr_el2" : "=r"(m));
    return (u32)m;
}

#define cur_vcpu (cur_vcpus[cpu_id()])

#endif /* ESHINE_VCPU_H */
