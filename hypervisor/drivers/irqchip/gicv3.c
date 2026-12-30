/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "kernel/include/spinlock.h"
#include "drivers/include/gicv3.h"
#include "drivers/include/vgic.h"
#include "kernel/include/console.h"
#include "kernel/include/panic.h"
#include "kernel/include/util.h"
#include "kernel/include/resource_policy.h"
#include "kernel/include/vcpu.h"
#include "kernel/include/vm.h"

static inline void wr32(u64 addr, u32 v)  { *(volatile u32 *)addr = v; }
static inline u32  rd32(u64 addr)          { return *(volatile u32 *)addr; }

#define GICD_CTLR            0x000
#define GICD_CTLR_EN_GRP1NS  (1u << 1)
#define GICD_ISENABLER       0x100
#define GICD_ICENABLER       0x180
#define GICD_ISPENDR         0x200
#define GICD_ICPENDR         0x280
#define GICD_ISACTIVER       0x300
#define GICR_TYPER          0x008
#define GICR_WAKER          0x014
#define GICR_PROCESSOR_SLEEP (1u << 1)
#define GICR_CHILDREN_ASLEEP (1u << 2)
#define GICR_IGROUPR0       0x080
#define GICR_ISENABLER0     0x100
#define GICR_ICENABLER0     0x180
#define GICR_ICPENDR0       0x280
#define GICR_ICACTIVER0     0x380
#define GICR_IPRIORITYR(n)  (0x400 + 4 * ((n) >> 2))

#define VGIC_PEND_Q_MASK    (VGIC_PEND_Q_CAP - 1u)

static void ppi_configure(u64 sgi_base, u32 mask)
{
    u32 group = 0;
    u32 id;

    wr32(sgi_base + GICR_ICENABLER0, mask);
    wr32(sgi_base + GICR_ICPENDR0, mask);
    wr32(sgi_base + GICR_ICACTIVER0, mask);
    for (id = 0; id < 32; id++) {
        if (!(mask & (1u << id)))
            continue;
        group |= 1u << id;
        {
            u64 addr = sgi_base + GICR_IPRIORITYR(id);
            u32 shift = 8 * (id & 3);
            u32 prio = rd32(addr);

            prio = (prio & ~(0xFFu << shift)) | (0x00u << shift);
            wr32(addr, prio);
        }
    }
    wr32(sgi_base + GICR_IGROUPR0, group);
    wr32(sgi_base + GICR_ISENABLER0, mask);
}

static inline struct vgic_pend_refs vgic_pend_refs_of(struct vcpu *v)
{
    return (struct vgic_pend_refs) {
        .q = v->vgic_pend_q,
        .head = &v->vgic_pend_head,
        .tail = &v->vgic_pend_tail,
        .count = &v->vgic_pend_count,
        .peak = &v->vgic_pend_peak,
        .enq = &v->vgic_overflow_enq,
        .drop = &v->vgic_overflow_drop,
    };
}

u64 gic_vif_vtr(void)
{
    u64 vtr;

    __asm__ volatile("mrs %0, ich_vtr_el2" : "=r"(vtr));
    return vtr;
}

u32 gic_vif_lrs(void)
{
    return vgic_vtr_nr_lrs(gic_vif_vtr());
}

u32 gic_vif_pre_bits(void)
{
    return vgic_vtr_pre_bits(gic_vif_vtr());
}

u32 gic_vif_pri_bits(void)
{
    return vgic_vtr_pri_bits(gic_vif_vtr());
}

u32 gic_vif_aprs(void)
{
    return vgic_vtr_nr_aprs(gic_vif_vtr());
}

#define VGIC_LRS(op) \
    op(0) op(1) op(2) op(3) op(4) op(5) op(6) op(7) \
    op(8) op(9) op(10) op(11) op(12) op(13) op(14) op(15)

u64 vgic_read_lr(u32 idx)
{
    u64 val = 0;

    if (idx >= gic_vif_lrs())
        return 0;
    switch (idx) {
#define READ_LR(n) case n: __asm__ volatile("mrs %0, ich_lr" #n "_el2" : "=r"(val)); break;
    VGIC_LRS(READ_LR)
#undef READ_LR
    default: break;
    }
    return val;
}

void vgic_write_lr(u32 idx, u64 val)
{
    if (idx >= gic_vif_lrs())
        return;
    switch (idx) {
#define WRITE_LR(n) case n: __asm__ volatile("msr ich_lr" #n "_el2, %0" :: "r"(val)); break;
    VGIC_LRS(WRITE_LR)
#undef WRITE_LR
    default: break;
    }
}

u32 vgic_read_ap0r(u32 idx)
{
    u64 val = 0;

    if (idx >= gic_vif_aprs())
        return 0;
    switch (idx) {
    case 0: __asm__ volatile("mrs %0, ich_ap0r0_el2" : "=r"(val)); break;
    case 1: __asm__ volatile("mrs %0, ich_ap0r1_el2" : "=r"(val)); break;
    case 2: __asm__ volatile("mrs %0, ich_ap0r2_el2" : "=r"(val)); break;
    case 3: __asm__ volatile("mrs %0, ich_ap0r3_el2" : "=r"(val)); break;
    default: break;
    }
    return (u32)val;
}

void vgic_write_ap0r(u32 idx, u32 val)
{
    u64 v = val;

    if (idx >= gic_vif_aprs())
        return;
    switch (idx) {
    case 0: __asm__ volatile("msr ich_ap0r0_el2, %0" :: "r"(v)); break;
    case 1: __asm__ volatile("msr ich_ap0r1_el2, %0" :: "r"(v)); break;
    case 2: __asm__ volatile("msr ich_ap0r2_el2, %0" :: "r"(v)); break;
    case 3: __asm__ volatile("msr ich_ap0r3_el2, %0" :: "r"(v)); break;
    default: break;
    }
}

u32 vgic_read_ap1r(u32 idx)
{
    u64 val = 0;

    if (idx >= gic_vif_aprs())
        return 0;
    switch (idx) {
    case 0: __asm__ volatile("mrs %0, ich_ap1r0_el2" : "=r"(val)); break;
    case 1: __asm__ volatile("mrs %0, ich_ap1r1_el2" : "=r"(val)); break;
    case 2: __asm__ volatile("mrs %0, ich_ap1r2_el2" : "=r"(val)); break;
    case 3: __asm__ volatile("mrs %0, ich_ap1r3_el2" : "=r"(val)); break;
    default: break;
    }
    return (u32)val;
}

void vgic_write_ap1r(u32 idx, u32 val)
{
    u64 v = val;

    if (idx >= gic_vif_aprs())
        return;
    switch (idx) {
    case 0: __asm__ volatile("msr ich_ap1r0_el2, %0" :: "r"(v)); break;
    case 1: __asm__ volatile("msr ich_ap1r1_el2, %0" :: "r"(v)); break;
    case 2: __asm__ volatile("msr ich_ap1r2_el2, %0" :: "r"(v)); break;
    case 3: __asm__ volatile("msr ich_ap1r3_el2, %0" :: "r"(v)); break;
    default: break;
    }
}

u64 vgic_read_hcr(void)
{
    u64 v;

    __asm__ volatile("mrs %0, ich_hcr_el2" : "=r"(v));
    return v;
}

void vgic_write_hcr(u64 val)
{
    __asm__ volatile("msr ich_hcr_el2, %0" :: "r"(val));
}

u64 vgic_read_misr(void)
{
    u64 v;

    __asm__ volatile("mrs %0, ich_misr_el2" : "=r"(v));
    return v;
}

void vgic_mi_disarm(void)
{
    u64 hcr = vgic_read_hcr();

    vgic_write_hcr(vgic_hcr_disarm_mi(hcr, cur_vcpu != NULL));
    __asm__ volatile("isb");
}

static u64 vgic_vcpu_lock(struct vcpu *v)
{
    return el2_spin_acquire(&v->vgic_lock, false, true);
}

static void vgic_vcpu_unlock(struct vcpu *v, u64 d)
{
    el2_spin_release(&v->vgic_lock, d, true);
}

u64 gicr_for_cpu(u32 cpu)
{
    u64 mpidr, affinity;

    if (cpu >= PLAT_HOST_CPUS)
        panic("Invalid GIC redistributor CPU");
    /* GICR_TYPER packs Aff3 directly above Aff2. */
    mpidr = host_mpidr[cpu];
    affinity = (mpidr & 0xffffffUL) | ((mpidr >> 8) & 0xff000000UL);
    for (u32 i = 0; i < PLAT_GICR_FRAMES; i++) {
        u64 rd = GICR_RD_BASE + i * GICR_STRIDE;
        u64 typer = *(volatile u64 *)(rd + GICR_TYPER);

        if ((typer >> 32) == affinity)
            return rd;
        if (typer & (1UL << 4))
            break;
    }
    panic("Missing GIC redistributor for host CPU");
}

static void gicr_wake(u64 rd)
{
    u64 start, hz;
    u64 waker = rd + GICR_WAKER;

    wr32(waker, rd32(waker) & ~GICR_PROCESSOR_SLEEP);
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(hz));
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(start));
    while (rd32(waker) & GICR_CHILDREN_ASLEEP) {
        u64 now;

        __asm__ volatile("mrs %0, cntpct_el0" : "=r"(now));
        if (now - start >= hz)
            panic("GIC redistributor wake timed out");
    }
}

/* Validate the executing PE before touching its private interrupt state. */
static u64 local_redistributor(u32 cpu)
{
    u64 mpidr;

    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(mpidr));
    if (cpu >= PLAT_HOST_CPUS || (mpidr & 0xff00ffffffUL) != host_mpidr[cpu])
        panic("Unexpected host CPU affinity");
    return gicr_for_cpu(cpu);
}

static void gicv3_cpu_init(u64 rd, bool secondary)
{
    gicr_wake(rd);
    ppi_configure(rd + GICR_SGI_OFFSET,
                  (1u << GIC_SGI_WAKE) | (1u << GIC_PPI_MI) |
                  (1u << GIC_PPI_HPTIMER) | (1u << GIC_PPI_VTIMER));

    __asm__ volatile("msr hcr_el2, %0" :: "r"(HCR_EL2_HOST));
    __asm__ volatile("msr icc_sre_el2, %0" :: "r"(3UL));
    __asm__ volatile("isb");
    __asm__ volatile("msr icc_pmr_el1, %0" :: "r"(0xFFUL));
    __asm__ volatile("msr icc_ctlr_el1, %0" :: "r"(2UL));
    __asm__ volatile("msr icc_igrpen1_el1, %0" :: "r"(1UL));
    /* Keep physical counter readable (EL1PCTEN=1) but trap CNTP_*_EL0 (EL1PCEN=0). */
    __asm__ volatile("msr cntp_ctl_el0, xzr");
    __asm__ volatile("msr cntp_cval_el0, xzr");
    __asm__ volatile("msr cnthctl_el2, %0" :: "r"(1UL));
    if (secondary)
        __asm__ volatile("msr cptr_el2, %0" :: "r"(CPTR_EL2_GUEST));
    __asm__ volatile("isb");
}

/* The polled device has deasserted its line. Never clear active state
 * on behalf of a CPU that may still own the interrupt. */
bool gicv3_quiesce_spi(u32 intid)
{
    if (intid < 32 || intid >= 1020)
        return false;
    u64 bank = GICD_BASE + 4UL * (intid / 32);
    u32 bit = 1u << (intid % 32);

    wr32(bank + GICD_ICENABLER, bit);
    wr32(bank + GICD_ICPENDR, bit);
    __asm__ volatile("dsb sy" ::: "memory");
    return !((rd32(bank + GICD_ISENABLER) | rd32(bank + GICD_ISPENDR) |
              rd32(bank + GICD_ISACTIVER)) & bit);
}

void gicv3_init(void)
{
    u64 rd = local_redistributor(PLAT_BOOT_CPU);

    wr32(GICD_BASE + GICD_CTLR, 0);
    gicv3_cpu_init(rd, false);
    wr32(GICD_BASE + GICD_CTLR, GICD_CTLR_EN_GRP1NS);
    vgic_enable();
}

void vgic_enable(void)
{
    u32 nr_lrs = gic_vif_lrs();
    u32 nr_aprs = gic_vif_aprs();
    u32 i;

    vgic_write_hcr(VGIC_HCR_HOST_IDLE);
    __asm__ volatile("isb");
    __asm__ volatile("msr ich_vmcr_el2, %0" :: "r"(VGIC_VMCR_RESET));
    for (i = 0; i < nr_aprs; i++) {
        vgic_write_ap0r(i, VGIC_AP_RESET);
        vgic_write_ap1r(i, VGIC_AP_RESET);
    }
    for (i = 0; i < nr_lrs; i++)
        vgic_write_lr(i, VGIC_LR_RESET);
    __asm__ volatile("isb");
}

void vgic_vcpu_reset(struct vcpu *v)
{
    u64 flags;
    u32 i;

    if (!v)
        return;
    flags = vgic_vcpu_lock(v);
    v->vmcr = VGIC_VMCR_RESET;
    for (i = 0; i < VGIC_MAX_APRS; i++) {
        v->vgic_ap0r[i] = VGIC_AP_RESET;
        v->vgic_ap1r[i] = VGIC_AP_RESET;
    }
    for (i = 0; i < VGIC_MAX_LRS; i++)
        v->vgic_lrs[i] = VGIC_LR_RESET;
    for (i = 0; i < VGIC_PEND_Q_CAP; i++)
        v->vgic_pend_q[i] = 0UL;
    v->vgic_pend_head = 0u;
    v->vgic_pend_tail = 0u;
    v->vgic_pend_count = 0u;
    v->vgic_pend_peak = 0u;
    v->vgic_mi_count = 0UL;
    v->vgic_overflow_enq = 0UL;
    v->vgic_overflow_drop = 0UL;
    v->vgic_eoi_count = 0UL;
    vgic_vcpu_unlock(v, flags);
}

void vgic_wake_waiter(void)
{
    /* Disable the timer to deassert the level interrupt. */
    __asm__ volatile("msr cntv_ctl_el0, %0" :: "r"(0UL));
    gicv3_eoi_drop(GIC_PPI_VTIMER);
}

static void vgic_pend_push_locked(struct vcpu *v, u64 lr, bool count_enq)
{
    struct vgic_pend_refs pq = vgic_pend_refs_of(v);

    vgic_pend_push(&pq, lr, count_enq);
}

static void vgic_pend_remove_intid_locked(struct vcpu *v, u32 vintid)
{
    struct vgic_pend_refs pq = vgic_pend_refs_of(v);

    vgic_pend_remove_intid(&pq, vintid);
}

/*
 * Try to load or merge a virtual interrupt into the local pCPU's hardware LRs.
 * Returns:
 *   1  if loaded into a free LR or merged with an existing LR for the same vINTID,
 *   0  if all hardware LRs are occupied by other interrupts,
 *  -1  if a hardware-backed LR with the same vINTID is currently Active.
 */
static int vgic_hw_try_load_locked(u64 lr)
{
    u32 nr = gic_vif_lrs();
    u64 orig[VGIC_MAX_LRS];
    u64 lrs[VGIC_MAX_LRS];
    u32 i;
    int rc;

    for (i = 0; i < nr; i++) {
        orig[i] = vgic_read_lr(i);
        lrs[i] = orig[i];
    }
    rc = vgic_hw_try_load(lrs, nr, lr);
    if (rc == 1) {
        for (i = 0; i < nr; i++) {
            if (lrs[i] != orig[i])
                vgic_write_lr(i, lrs[i]);
        }
    }
    return rc;
}

static bool vgic_hw_has_pending_intid(u32 vintid)
{
    u32 nr = gic_vif_lrs();
    u32 i;

    for (i = 0; i < nr; i++) {
        u64 cur = vgic_read_lr(i);
        u32 st = vgic_lr_state(cur);

        if ((st == 1u || st == 3u) && vgic_lr_vintid(cur) == vintid)
            return true;
    }
    return false;
}

static void vgic_vcpu_drain_locked(struct vcpu *v)
{
    struct vgic_pend_refs pq = vgic_pend_refs_of(v);
    u32 nr = gic_vif_lrs();
    u64 orig[VGIC_MAX_LRS];
    u64 lrs[VGIC_MAX_LRS];
    u32 i;

    if (v->vgic_pend_count == 0u)
        return;
    for (i = 0; i < nr; i++) {
        orig[i] = vgic_read_lr(i);
        lrs[i] = orig[i];
    }
    vgic_drain_lrs(&pq, lrs, nr);
    for (i = 0; i < nr; i++) {
        if (lrs[i] != orig[i])
            vgic_write_lr(i, lrs[i]);
    }
}

/*
 * Program ICH_HCR_EL2 maintenance interrupt enables so MI fires when LR space
 * opens up, while guaranteeing ICH_MISR_EL2 == 0 right now (no MI storm).
 */
static void vgic_sync_mi_locked(struct vcpu *v)
{
    u32 nr = gic_vif_lrs();
    u64 lrs[VGIC_MAX_LRS];
    u64 cur_hcr, hcr;
    u32 i;

    cur_hcr = vgic_read_hcr();
    v->vgic_eoi_count += vgic_hcr_eoi_count(cur_hcr);
    for (i = 0; i < nr; i++)
        lrs[i] = vgic_read_lr(i);
    hcr = vgic_compute_hcr(lrs, nr, v->vgic_pend_count);
    vgic_write_hcr(hcr);
    __asm__ volatile("isb");
}

void vgic_vcpu_load(struct vcpu *v)
{
    u32 nr_lrs = gic_vif_lrs();
    u32 nr_aprs = gic_vif_aprs();
    u64 flags;
    u32 i;

    flags = vgic_vcpu_lock(v);
    vgic_write_hcr(VGIC_HCR_HOST_IDLE);
    __asm__ volatile("msr ich_vmcr_el2, %0" :: "r"(v->vmcr));
    for (i = 0; i < nr_aprs; i++) {
        vgic_write_ap0r(i, v->vgic_ap0r[i]);
        vgic_write_ap1r(i, v->vgic_ap1r[i]);
    }
    for (i = 0; i < nr_lrs; i++)
        vgic_write_lr(i, v->vgic_lrs[i]);
    vgic_vcpu_drain_locked(v);
    vgic_sync_mi_locked(v);
    vgic_vcpu_unlock(v, flags);
}

void vgic_vcpu_save(struct vcpu *v)
{
    u32 nr_lrs = gic_vif_lrs();
    u32 nr_aprs = gic_vif_aprs();
    u64 flags, hcr;
    u32 i;

    flags = vgic_vcpu_lock(v);
    hcr = vgic_read_hcr();
    v->vgic_eoi_count += vgic_hcr_eoi_count(hcr);
    vgic_write_hcr(VGIC_HCR_HOST_IDLE);
    __asm__ volatile("isb");
    __asm__ volatile("mrs %0, ich_vmcr_el2" : "=r"(v->vmcr));
    __asm__ volatile("msr ich_vmcr_el2, %0" :: "r"(VGIC_VMCR_RESET));
    for (i = 0; i < nr_aprs; i++) {
        v->vgic_ap0r[i] = vgic_read_ap0r(i);
        v->vgic_ap1r[i] = vgic_read_ap1r(i);
        vgic_write_ap0r(i, VGIC_AP_RESET);
        vgic_write_ap1r(i, VGIC_AP_RESET);
    }
    for (i = 0; i < nr_lrs; i++) {
        v->vgic_lrs[i] = vgic_read_lr(i);
        vgic_write_lr(i, VGIC_LR_RESET);
    }
    __asm__ volatile("isb");
    vgic_vcpu_unlock(v, flags);
}

void vgic_vcpu_inject_lr(struct vcpu *v, u64 lr)
{
    u64 flags;

    if (!v)
        return;
    flags = vgic_vcpu_lock(v);
    if (v == cur_vcpu) {
        if (v->vgic_pend_count == 0u) {
            if (vgic_hw_try_load_locked(lr) != 1) {
                vgic_pend_push_locked(v, lr, true);
                vgic_vcpu_drain_locked(v);
            }
        } else {
            if (!vgic_hw_has_pending_intid(vgic_lr_vintid(lr)))
                vgic_pend_push_locked(v, lr, true);
            vgic_vcpu_drain_locked(v);
        }
        vgic_sync_mi_locked(v);
    } else {
        vgic_pend_push_locked(v, lr, true);
    }
    vgic_vcpu_unlock(v, flags);
}

void vgic_vcpu_inject_spi(struct vcpu *v, u32 intid, u8 prio)
{
    u64 lr = (u64)intid
           | ((u64)(prio & 0xFFu) << 48)
           | ICH_LR_GROUP1 | ICH_LR_PENDING;

    vgic_vcpu_inject_lr(v, lr);
}

void vgic_handle_mi(struct vcpu *v)
{
    u64 flags;

    if (!v) {
        vgic_mi_disarm();
        return;
    }
    flags = vgic_vcpu_lock(v);
    v->vgic_mi_count++;
    vgic_vcpu_drain_locked(v);
    vgic_sync_mi_locked(v);
    if (vgic_read_misr() != 0UL) {
        v->vgic_eoi_count += vgic_hcr_eoi_count(vgic_read_hcr());
        vgic_write_hcr(ICH_HCR_EN);
        __asm__ volatile("isb");
    }
    vgic_vcpu_unlock(v, flags);
}

static u64 vgic_vcpu_lr_locked(const struct vcpu *v, u32 i)
{
    return v == cur_vcpu ? vgic_read_lr(i) : v->vgic_lrs[i];
}

bool vgic_vcpu_has_pending(struct vcpu *v)
{
    u32 nr = gic_vif_lrs();
    u64 flags;
    bool hit = false;
    u32 i;

    if (!v)
        return false;
    flags = vgic_vcpu_lock(v);
    if (v->vgic_pend_count > 0u) {
        hit = true;
    } else {
        for (i = 0; i < nr; i++) {
            u64 lr = vgic_vcpu_lr_locked(v, i);

            if (lr & ICH_LR_PENDING) {
                hit = true;
                break;
            }
        }
    }
    vgic_vcpu_unlock(v, flags);
    return hit;
}

bool vgic_vcpu_vtimer_inflight(struct vcpu *v)
{
    u32 nr = gic_vif_lrs();
    u64 flags;
    bool hit = false;
    u32 i, k;

    if (!v) {
        for (i = 0; i < nr; i++) {
            u64 lr = vgic_read_lr(i);

            if ((lr & ICH_LR_HW) && (lr & ICH_LR_PENDING))
                return true;
        }
        return false;
    }
    flags = vgic_vcpu_lock(v);
    for (i = 0; i < nr; i++) {
        u64 lr = vgic_vcpu_lr_locked(v, i);

        if ((lr & ICH_LR_HW) && (lr & ICH_LR_PENDING)) {
            hit = true;
            break;
        }
    }
    if (!hit) {
        for (k = 0; k < v->vgic_pend_count; k++) {
            u32 idx = (v->vgic_pend_head + k) & VGIC_PEND_Q_MASK;
            u64 lr = v->vgic_pend_q[idx];

            if ((lr & ICH_LR_HW) && (lr & ICH_LR_PENDING)) {
                hit = true;
                break;
            }
        }
    }
    vgic_vcpu_unlock(v, flags);
    return hit;
}

bool vtimer_inflight(void)
{
    /*
     * Switching timers can drop a pending hardware interrupt. Keep the owner
     * running until it acknowledges the interrupt.
     */
    struct vcpu *ov = vm_vtimer_runnable_owner(cpu_id());

    if (ov)
        return vgic_vcpu_vtimer_inflight(ov);
    return vgic_vcpu_vtimer_inflight(NULL);
}

u64 vgic_make_vtimer_lr(u8 prio)
{
    return GIC_PPI_VTIMER | (GIC_PPI_VTIMER << 32)
         | ((u64)(prio & 0xFFu) << 48)
         | ICH_LR_GROUP1 | ICH_LR_PENDING | ICH_LR_HW;
}

void vgic_inject_vtimer(u8 prio)
{
    vgic_vcpu_inject_lr(cur_vcpu, vgic_make_vtimer_lr(prio));
}

/* Route or withdraw the external NIC SPI using dynamic LR helpers. */
void vgic_route_ext(bool pending)
{
    struct vcpu *v = cur_vcpu;

    if (!v)
        return;
    if (pending) {
        vgic_vcpu_inject_lr(v, GIC_SPI_EXT | ICH_LR_GROUP1 | ICH_LR_PENDING);
        return;
    }
    {
        u32 nr = gic_vif_lrs();
        u64 flags = vgic_vcpu_lock(v);
        u32 i;

        for (i = 0; i < nr; i++) {
            u64 lr = vgic_read_lr(i);
            u64 st = (lr >> 62) & 3UL;

            if (st == 1UL && (u32)lr == GIC_SPI_EXT)
                vgic_write_lr(i, 0UL);
        }
        vgic_pend_remove_intid_locked(v, GIC_SPI_EXT);
        vgic_sync_mi_locked(v);
        vgic_vcpu_unlock(v, flags);
    }
}

void vgic_inject_sgi(u32 intid, u8 prio)
{
    u64 lr = (u64)(intid & 0xFu)
           | ((u64)(prio & 0xFFu) << 48)
           | ICH_LR_GROUP1 | ICH_LR_PENDING;

    vgic_vcpu_inject_lr(cur_vcpu, lr);
}

void vgic_inject_uart(void)
{
    vgic_vcpu_inject_lr(cur_vcpu, GIC_SPI_UART | ICH_LR_GROUP1 | ICH_LR_PENDING);
}

void vgic_inject_virtio(void)
{
    vgic_vcpu_inject_lr(cur_vcpu, GIC_SPI_VIRTIO | ICH_LR_GROUP1 | ICH_LR_PENDING);
}

void vgic_inject_vnet(void)
{
    vgic_vcpu_inject_lr(cur_vcpu, GIC_SPI_VNET | ICH_LR_GROUP1 | ICH_LR_PENDING);
}

void vgic_dump_stats(void)
{
    u64 vtr = gic_vif_vtr();
    u64 hw_vmcr, hw_ap0 = 0, hw_ap1 = 0;
    u32 nr_aprs = vgic_vtr_nr_aprs(vtr);
    u32 id, vi, i;

    __asm__ volatile("mrs %0, ich_vmcr_el2" : "=r"(hw_vmcr));
    for (i = 0; i < nr_aprs; i++) {
        hw_ap0 |= vgic_read_ap0r(i);
        hw_ap1 |= vgic_read_ap1r(i);
    }

    console_puts("vgic: nr_lrs=");
    util_putdec(vgic_vtr_nr_lrs(vtr));
    console_puts(" spi_banks=");
    util_putdec(VGIC_SPI_WORDS);
    console_puts(" spi_count=");
    util_putdec(VGIC_SPI_COUNT);
    console_puts(" hcr=0x");
    console_puthex(vgic_read_hcr());
    console_puts(" misr=0x");
    console_puthex(vgic_read_misr());
    console_puts("\n");

    console_puts("vgic-hw: vtr=0x");
    console_puthex(vtr);
    console_puts(" pre_bits=");
    util_putdec(vgic_vtr_pre_bits(vtr));
    console_puts(" pri_bits=");
    util_putdec(vgic_vtr_pri_bits(vtr));
    console_puts(" nr_aprs=");
    util_putdec(nr_aprs);
    console_puts(" vmcr=0x");
    console_puthex(hw_vmcr);
    console_puts(" ap0=0x");
    console_puthex(hw_ap0);
    console_puts(" ap1=0x");
    console_puthex(hw_ap1);
    console_puts("\n");

    for (id = 0; id < ESHINE_MAX_VMS; id++) {
        u32 nvc = vm_vcpu_count(id);

        for (vi = 0; vi < nvc; vi++) {
            struct vcpu *v = vm_vcpu_idx(id, vi);
            u64 flags = vgic_vcpu_lock(v);
            u64 mi = v->vgic_mi_count;
            u64 enq = v->vgic_overflow_enq;
            u64 drop = v->vgic_overflow_drop;
            u64 eoi = v->vgic_eoi_count;
            u64 vmcr = v->vmcr;
            u64 ap0 = 0, ap1 = 0;
            u32 peak = v->vgic_pend_peak;
            u32 pend = v->vgic_pend_count;

            for (i = 0; i < nr_aprs; i++) {
                ap0 |= v->vgic_ap0r[i];
                ap1 |= v->vgic_ap1r[i];
            }
            vgic_vcpu_unlock(v, flags);
            console_puts("vm");
            util_putdec(id);
            console_puts(".v");
            util_putdec(vi);
            console_puts(": mi=");
            util_putdec(mi);
            console_puts(" enq=");
            util_putdec(enq);
            console_puts(" peak=");
            util_putdec(peak);
            console_puts(" pend=");
            util_putdec(pend);
            console_puts(" drop=");
            util_putdec(drop);
            console_puts(" eoi=");
            util_putdec(eoi);
            console_puts(" vmcr=0x");
            console_puthex(vmcr);
            console_puts(" ap0=0x");
            console_puthex(ap0);
            console_puts(" ap1=0x");
            console_puthex(ap1);
            console_puts("\n");
        }
    }
}

void vgic_inject_virtio_spi(u32 intid)
{
    vgic_vcpu_inject_lr(cur_vcpu, (u64)intid | ICH_LR_GROUP1 | ICH_LR_PENDING);
}

u64 gicv3_claim(void)
{
    u64 v;

    __asm__ volatile("mrs %0, icc_iar1_el1" : "=r"(v));
    return v;
}

void gicv3_eoi_dir(u64 intid)
{
    __asm__ volatile("msr icc_eoir1_el1, %0" :: "r"(intid));
    __asm__ volatile("msr icc_dir_el1, %0" :: "r"(intid));
}

void gicv3_eoi_drop(u64 intid)
{
    __asm__ volatile("msr icc_eoir1_el1, %0" :: "r"(intid));
}

void gicv3_send_sgi(u32 cpu, u32 sgi)
{
    u64 mpidr, aff0, aff1, aff2, aff3, val;

    if (cpu >= PLAT_HOST_CPUS || sgi >= 16U)
        return;
    mpidr = host_mpidr[cpu];
    aff0 = mpidr & 0xFFUL;
    if (aff0 >= 16UL)
        return;
    aff1 = (mpidr >> 8) & 0xFFUL;
    aff2 = (mpidr >> 16) & 0xFFUL;
    aff3 = (mpidr >> 32) & 0xFFUL;
    val = (aff3 << 48) | (aff2 << 32) | ((u64)sgi << 24) |
          (aff1 << 16) | (1UL << aff0);
    __asm__ volatile("dsb ishst\n\tmsr icc_sgi1r_el1, %0\n\tisb"
                     :: "r"(val) : "memory");
}

void gicv3_secondary_init(u32 cpu)
{
    gicv3_cpu_init(local_redistributor(cpu), true);
    vgic_enable();
}
