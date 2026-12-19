/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "drivers/include/gicv3.h"
#include "kernel/include/panic.h"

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

    __asm__ volatile("mrs %0, ich_vtr_el2" : "=r"(vtr));
    return (u32)(vtr & 0x1FUL) + 1u;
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

void gicv3_init(void)
{
    u64 rd = gicr_for_cpu(0);

    wr32(GICD_BASE + GICD_CTLR, 0);
    gicr_wake(rd);
    ppi_configure(rd + GICR_SGI_OFFSET,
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
    __asm__ volatile("isb");
    wr32(GICD_BASE + GICD_CTLR, GICD_CTLR_EN_GRP1NS);
    vgic_enable();
}

#define ICH_VMCR_VENG1   (1UL << 1)
#define ICH_LR_GROUP1    (1UL << 60)
#define ICH_LR_HW        (1UL << 61)
#define ICH_LR_PENDING   (1UL << 62)

void vgic_enable(void)
{
    __asm__ volatile("msr ich_vmcr_el2, %0"
                     :: "r"((0xFFUL << 24) | ICH_VMCR_VENG1));
    __asm__ volatile("msr ich_hcr_el2, %0" :: "r"(1UL));
    __asm__ volatile("isb");
}

void vgic_wake_waiter(void)
{
    /* Disable the timer to deassert the level interrupt. */
    __asm__ volatile("msr cntv_ctl_el0, %0" :: "r"(0UL));
    gicv3_eoi_drop(GIC_PPI_VTIMER);
}

bool vtimer_inflight(void)
{
    /*
     * Switching timers can drop a pending hardware interrupt. Keep the owner
     * running until it acknowledges the interrupt.
     */
    u64 lr;

    __asm__ volatile("mrs %0, ich_lr0_el2" : "=r"(lr));
    return (lr & ICH_LR_HW) && (lr & ICH_LR_PENDING);
}

u64 vgic_make_vtimer_lr(u8 prio)
{
    return GIC_PPI_VTIMER | (GIC_PPI_VTIMER << 32)
         | ((u64)(prio & 0xFFu) << 48)
         | ICH_LR_GROUP1 | ICH_LR_PENDING | ICH_LR_HW;
}

void vgic_inject_vtimer(u8 prio)
{
    __asm__ volatile("msr ich_lr0_el2, %0"
                     :: "r"(vgic_make_vtimer_lr(prio)));
    __asm__ volatile("isb");
}

/* Reuse the SGI list register only on entries without a queued SGI.
 * Remove our pending SPI on a switch away from its owner. */
void vgic_route_ext(bool pending)
{
    u64 lr;
    __asm__ volatile("mrs %0, ich_lr2_el2" : "=r"(lr));
    if ((lr >> 62) && (u32)lr != GIC_SPI_EXT)
        return;
    if (!pending && (u32)lr != GIC_SPI_EXT)
        return;
    if (pending && (lr >> 62))
        return;
    lr = pending ? GIC_SPI_EXT | ICH_LR_GROUP1 | ICH_LR_PENDING : 0;
    __asm__ volatile("msr ich_lr2_el2, %0; isb" :: "r"(lr));
}

void vgic_inject_sgi(u32 intid, u8 prio)
{
    u64 lr = (u64)(intid & 0xFu)
           | ((u64)(prio & 0xFFu) << 48)
           | ICH_LR_GROUP1 | ICH_LR_PENDING;

    __asm__ volatile("msr ich_lr2_el2, %0" :: "r"(lr));
    __asm__ volatile("isb");
}

void vgic_inject_uart(void)
{
    u64 lr = GIC_SPI_UART | ICH_LR_GROUP1 | ICH_LR_PENDING;

    __asm__ volatile("msr ich_lr1_el2, %0" :: "r"(lr));
    __asm__ volatile("isb");
}

void vgic_inject_virtio(void)
{
    u64 lr = GIC_SPI_VIRTIO | ICH_LR_GROUP1 | ICH_LR_PENDING;

    __asm__ volatile("msr ich_lr3_el2, %0" :: "r"(lr));
    __asm__ volatile("isb");
}

void vgic_inject_vnet(void)
{
    /* Share LR3 with the block device when LR4 is unavailable. */
    u64 lr = GIC_SPI_VNET | ICH_LR_GROUP1 | ICH_LR_PENDING;

    if (gic_vif_lrs() >= 5) {
        __asm__ volatile("msr ich_lr4_el2, %0" :: "r"(lr));
    } else {
        __asm__ volatile("msr ich_lr3_el2, %0" :: "r"(lr));
    }
    __asm__ volatile("isb");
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
    u64 rd = gicr_for_cpu(cpu);

    gicr_wake(rd);
    ppi_configure(rd + GICR_SGI_OFFSET,
                  (1u << GIC_PPI_VTIMER) | (1u << GIC_PPI_HPTIMER));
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
