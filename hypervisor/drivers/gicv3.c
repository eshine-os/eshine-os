/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "drivers/include/gicv3.h"
#include "drivers/include/vgic.h"
#include "kernel/include/console.h"
#include "kernel/include/panic.h"
#include "kernel/include/util.h"
#include "kernel/include/vcpu.h"
#include "kernel/include/vm.h"

static inline void wr32(u64 addr, u32 v)  { *(volatile u32 *)addr = v; }
static inline u32  rd32(u64 addr)          { return *(volatile u32 *)addr; }

#define GICD_CTLR            0x000
#define GICD_CTLR_EN_GRP1NS  (1u << 1)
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
    for (id = 16; id < 32; id++) {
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

u32 gic_vif_lrs(void)
{
    u64 vtr;
    u32 n;

    __asm__ volatile("mrs %0, ich_vtr_el2" : "=r"(vtr));
    n = (u32)(vtr & 0x1FUL) + 1u;
    return n > VGIC_MAX_LRS ? VGIC_MAX_LRS : n;
}

u64 vgic_read_lr(u32 idx)
{
    u64 val = 0;

    if (idx >= gic_vif_lrs())
        return 0;
    switch (idx) {
    case 0:  __asm__ volatile("mrs %0, ich_lr0_el2"  : "=r"(val)); break;
    case 1:  __asm__ volatile("mrs %0, ich_lr1_el2"  : "=r"(val)); break;
    case 2:  __asm__ volatile("mrs %0, ich_lr2_el2"  : "=r"(val)); break;
    case 3:  __asm__ volatile("mrs %0, ich_lr3_el2"  : "=r"(val)); break;
    case 4:  __asm__ volatile("mrs %0, ich_lr4_el2"  : "=r"(val)); break;
    case 5:  __asm__ volatile("mrs %0, ich_lr5_el2"  : "=r"(val)); break;
    case 6:  __asm__ volatile("mrs %0, ich_lr6_el2"  : "=r"(val)); break;
    case 7:  __asm__ volatile("mrs %0, ich_lr7_el2"  : "=r"(val)); break;
    case 8:  __asm__ volatile("mrs %0, ich_lr8_el2"  : "=r"(val)); break;
    case 9:  __asm__ volatile("mrs %0, ich_lr9_el2"  : "=r"(val)); break;
    case 10: __asm__ volatile("mrs %0, ich_lr10_el2" : "=r"(val)); break;
    case 11: __asm__ volatile("mrs %0, ich_lr11_el2" : "=r"(val)); break;
    case 12: __asm__ volatile("mrs %0, ich_lr12_el2" : "=r"(val)); break;
    case 13: __asm__ volatile("mrs %0, ich_lr13_el2" : "=r"(val)); break;
    case 14: __asm__ volatile("mrs %0, ich_lr14_el2" : "=r"(val)); break;
    case 15: __asm__ volatile("mrs %0, ich_lr15_el2" : "=r"(val)); break;
    default: break;
    }
    return val;
}

void vgic_write_lr(u32 idx, u64 val)
{
    if (idx >= gic_vif_lrs())
        return;
    switch (idx) {
    case 0:  __asm__ volatile("msr ich_lr0_el2, %0"  :: "r"(val)); break;
    case 1:  __asm__ volatile("msr ich_lr1_el2, %0"  :: "r"(val)); break;
    case 2:  __asm__ volatile("msr ich_lr2_el2, %0"  :: "r"(val)); break;
    case 3:  __asm__ volatile("msr ich_lr3_el2, %0"  :: "r"(val)); break;
    case 4:  __asm__ volatile("msr ich_lr4_el2, %0"  :: "r"(val)); break;
    case 5:  __asm__ volatile("msr ich_lr5_el2, %0"  :: "r"(val)); break;
    case 6:  __asm__ volatile("msr ich_lr6_el2, %0"  :: "r"(val)); break;
    case 7:  __asm__ volatile("msr ich_lr7_el2, %0"  :: "r"(val)); break;
    case 8:  __asm__ volatile("msr ich_lr8_el2, %0"  :: "r"(val)); break;
    case 9:  __asm__ volatile("msr ich_lr9_el2, %0"  :: "r"(val)); break;
    case 10: __asm__ volatile("msr ich_lr10_el2, %0" :: "r"(val)); break;
    case 11: __asm__ volatile("msr ich_lr11_el2, %0" :: "r"(val)); break;
    case 12: __asm__ volatile("msr ich_lr12_el2, %0" :: "r"(val)); break;
    case 13: __asm__ volatile("msr ich_lr13_el2, %0" :: "r"(val)); break;
    case 14: __asm__ volatile("msr ich_lr14_el2, %0" :: "r"(val)); break;
    case 15: __asm__ volatile("msr ich_lr15_el2, %0" :: "r"(val)); break;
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
    vgic_write_hcr(ICH_HCR_EN);
    __asm__ volatile("isb");
}

static u64 vgic_vcpu_lock(struct vcpu *v)
{
    u64 d;

    __asm__ volatile("mrs %0, daif" : "=r"(d));
    __asm__ volatile("msr daifset, #0xf" ::: "memory");
    for (;;) {
        u64 val, ok;

        __asm__ volatile("ldaxr %0, [%1]"
                         : "=r"(val) : "r"(&v->vgic_lock) : "memory");
        if (!val) {
            __asm__ volatile("stxr %w0, %2, [%1]"
                             : "=&r"(ok)
                             : "r"(&v->vgic_lock), "r"(1UL) : "memory");
            if (!ok)
                return d;
        }
        __asm__ volatile("wfe");
    }
}

static void vgic_vcpu_unlock(struct vcpu *v, u64 d)
{
    __asm__ volatile("stlr %0, [%1]"
                     :: "r"(0UL), "r"(&v->vgic_lock) : "memory");
    __asm__ volatile("sev");
    __asm__ volatile("msr daif, %0" :: "r"(d) : "memory");
}

/*
 * GICR_TYPER[63:32] is the affinity, not a logical CPU number. Both supported
 * topologies have Aff3 == 0 and fixed 128 KiB GICv3 frames.
 */
u64 gicr_for_cpu(u32 cpu)
{
    for (u32 i = 0; i < PLAT_GICR_FRAMES; i++) {
        u64 rd = GICR_RD_BASE + i * GICR_STRIDE;
        u64 typer = *(volatile u64 *)(rd + GICR_TYPER);

        if ((typer >> 32) == PLAT_CPU_MPIDR(cpu))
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
    if ((mpidr & 0xff00ffffffUL) != PLAT_CPU_MPIDR(cpu))
        panic("Unexpected host CPU affinity");
    return gicr_for_cpu(cpu);
}

void gicv3_init(void)
{
    u64 rd = local_redistributor(0);

    wr32(GICD_BASE + GICD_CTLR, 0);
    gicr_wake(rd);
    ppi_configure(rd + GICR_SGI_OFFSET,
                  (1u << GIC_PPI_MI) | (1u << GIC_PPI_HPTIMER) |
                  (1u << GIC_PPI_VTIMER));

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
    __asm__ volatile("isb");
    wr32(GICD_BASE + GICD_CTLR, GICD_CTLR_EN_GRP1NS);
    vgic_enable();
}

void vgic_enable(void)
{
    u32 nr = gic_vif_lrs();
    u32 i;

    for (i = 0; i < nr; i++)
        vgic_write_lr(i, 0UL);
    __asm__ volatile("msr ich_vmcr_el2, %0"
                     :: "r"((0xFFUL << 24) | ICH_VMCR_VENG1));
    vgic_write_hcr(ICH_HCR_EN);
    __asm__ volatile("isb");
}

void vgic_wake_waiter(void)
{
    /* Disable the timer to deassert the level interrupt. */
    __asm__ volatile("msr cntv_ctl_el0, %0" :: "r"(0UL));
    gicv3_eoi_drop(GIC_PPI_VTIMER);
}

static bool vgic_pend_contains_locked(const struct vcpu *v, u32 vintid)
{
    u32 k;

    for (k = 0; k < v->vgic_pend_count; k++) {
        u32 idx = (v->vgic_pend_head + k) & VGIC_PEND_Q_MASK;

        if ((u32)v->vgic_pend_q[idx] == vintid)
            return true;
    }
    return false;
}

static void vgic_pend_push_locked(struct vcpu *v, u64 lr, bool count_enq)
{
    if (vgic_pend_contains_locked(v, (u32)lr))
        return;
    if (v->vgic_pend_count >= VGIC_PEND_Q_CAP) {
        v->vgic_overflow_drop++;
        return;
    }
    v->vgic_pend_q[v->vgic_pend_tail] = lr;
    v->vgic_pend_tail = (u16)((v->vgic_pend_tail + 1u) & VGIC_PEND_Q_MASK);
    v->vgic_pend_count++;
    if (count_enq) {
        v->vgic_overflow_enq++;
        if (v->vgic_pend_count > v->vgic_pend_peak)
            v->vgic_pend_peak = v->vgic_pend_count;
    }
}

static void vgic_pend_remove_intid_locked(struct vcpu *v, u32 vintid)
{
    u32 n = v->vgic_pend_count;
    u32 k;

    for (k = 0; k < n; k++) {
        u64 lr = v->vgic_pend_q[v->vgic_pend_head];

        v->vgic_pend_head = (u16)((v->vgic_pend_head + 1u) & VGIC_PEND_Q_MASK);
        v->vgic_pend_count--;
        if ((u32)lr != vintid) {
            v->vgic_pend_q[v->vgic_pend_tail] = lr;
            v->vgic_pend_tail =
                (u16)((v->vgic_pend_tail + 1u) & VGIC_PEND_Q_MASK);
            v->vgic_pend_count++;
        }
    }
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
    u32 vintid = (u32)lr;
    u32 free_slot = nr;
    u32 i;

    for (i = 0; i < nr; i++) {
        u64 cur = vgic_read_lr(i);
        u64 st = (cur >> 62) & 3UL;

        if (st == 0UL) {
            if (free_slot == nr)
                free_slot = i;
        } else if ((u32)cur == vintid) {
            if (st == 1UL || st == 3UL)
                return 1;
            if (!(cur & ICH_LR_HW) && !(lr & ICH_LR_HW)) {
                vgic_write_lr(i, cur | ICH_LR_PENDING);
                return 1;
            }
            return -1;
        }
    }
    if (free_slot < nr) {
        vgic_write_lr(free_slot, lr);
        return 1;
    }
    return 0;
}

static bool vgic_hw_has_pending_intid(u32 vintid)
{
    u32 nr = gic_vif_lrs();
    u32 i;

    for (i = 0; i < nr; i++) {
        u64 cur = vgic_read_lr(i);
        u64 st = (cur >> 62) & 3UL;

        if ((st == 1UL || st == 3UL) && (u32)cur == vintid)
            return true;
    }
    return false;
}

static void vgic_vcpu_drain_locked(struct vcpu *v)
{
    u32 n = v->vgic_pend_count;
    u32 k;

    for (k = 0; k < n; k++) {
        u64 lr = v->vgic_pend_q[v->vgic_pend_head];
        int rc = vgic_hw_try_load_locked(lr);

        if (rc == 0)
            break;
        v->vgic_pend_head = (u16)((v->vgic_pend_head + 1u) & VGIC_PEND_Q_MASK);
        v->vgic_pend_count--;
        if (rc < 0)
            vgic_pend_push_locked(v, lr, false);
    }
}

/*
 * Program ICH_HCR_EL2 maintenance interrupt enables so MI fires when LR space
 * opens up, while guaranteeing ICH_MISR_EL2 == 0 right now (no MI storm).
 */
static void vgic_sync_mi_locked(struct vcpu *v)
{
    u32 nr = gic_vif_lrs();
    u32 pending = 0, active = 0, i;
    u64 hcr = ICH_HCR_EN;

    if (v->vgic_pend_count > 0u) {
        for (i = 0; i < nr; i++) {
            u64 st = (vgic_read_lr(i) >> 62) & 3UL;

            if (st == 1UL || st == 3UL)
                pending++;
            else if (st == 2UL)
                active++;
        }
        if (pending > 0u)
            hcr |= ICH_HCR_NPIE;
        else if (active > 1u)
            hcr |= ICH_HCR_UIE;
    }
    vgic_write_hcr(hcr);
    __asm__ volatile("isb");
}

void vgic_vcpu_load(struct vcpu *v)
{
    u32 nr = gic_vif_lrs();
    u64 flags;
    u32 i;

    flags = vgic_vcpu_lock(v);
    for (i = 0; i < nr; i++)
        vgic_write_lr(i, v->vgic_lrs[i]);
    __asm__ volatile("msr ich_vmcr_el2, %0" :: "r"(v->vmcr));
    vgic_vcpu_drain_locked(v);
    vgic_sync_mi_locked(v);
    vgic_vcpu_unlock(v, flags);
}

void vgic_vcpu_save(struct vcpu *v)
{
    u32 nr = gic_vif_lrs();
    u64 flags;
    u32 i;

    flags = vgic_vcpu_lock(v);
    vgic_write_hcr(ICH_HCR_EN);
    for (i = 0; i < nr; i++) {
        v->vgic_lrs[i] = vgic_read_lr(i);
        vgic_write_lr(i, 0UL);
    }
    __asm__ volatile("mrs %0, ich_vmcr_el2" : "=r"(v->vmcr));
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
            if (vgic_hw_try_load_locked(lr) != 1)
                vgic_pend_push_locked(v, lr, true);
        } else {
            if (!vgic_hw_has_pending_intid((u32)lr))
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
        vgic_write_hcr(ICH_HCR_EN);
        __asm__ volatile("isb");
    }
    vgic_vcpu_unlock(v, flags);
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
            u64 lr = (v == cur_vcpu) ? vgic_read_lr(i) : v->vgic_lrs[i];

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
        u64 lr = (v == cur_vcpu) ? vgic_read_lr(i) : v->vgic_lrs[i];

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
    u32 id, vi;

    console_puts("vgic: nr_lrs=");
    util_putdec(gic_vif_lrs());
    console_puts(" spi_banks=");
    util_putdec(VGIC_SPI_WORDS);
    console_puts(" spi_count=");
    util_putdec(VGIC_SPI_COUNT);
    console_puts(" hcr=0x");
    console_puthex(vgic_read_hcr());
    console_puts(" misr=0x");
    console_puthex(vgic_read_misr());
    console_puts("\n");

    for (id = 0; id < ESHINE_MAX_VMS; id++) {
        u32 nvc = vm_vcpu_count(id);

        for (vi = 0; vi < nvc; vi++) {
            struct vcpu *v = vm_vcpu_idx(id, vi);
            u64 flags = vgic_vcpu_lock(v);
            u64 mi = v->vgic_mi_count;
            u64 enq = v->vgic_overflow_enq;
            u64 drop = v->vgic_overflow_drop;
            u32 peak = v->vgic_pend_peak;
            u32 pend = v->vgic_pend_count;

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

void gicv3_secondary_init(u32 cpu)
{
    u64 rd = local_redistributor(cpu);

    gicr_wake(rd);
    ppi_configure(rd + GICR_SGI_OFFSET,
                  (1u << GIC_PPI_MI) | (1u << GIC_PPI_VTIMER) |
                  (1u << GIC_PPI_HPTIMER));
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
    __asm__ volatile("msr cptr_el2, xzr");
    __asm__ volatile("isb");
    vgic_enable();
}
