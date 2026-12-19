/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#ifndef GUEST_GIC_H
#define GUEST_GIC_H

#include "ipa.h"

typedef unsigned long long u64;

/* With HCR_EL2.IMO set, EL1 accesses the virtual CPU interface. */
#define GUEST_INTID_VTIMER   27UL
#define GUEST_INTID_UART     33UL
#define GUEST_INTID_VIRTIO   35UL
#define GUEST_INTID_IPI      0UL
#define GUEST_INTID_SPURIOUS 1023UL

static inline void gic_guest_enable(void)
{
    __asm__ volatile("msr icc_pmr_el1, %0" :: "r"(0xFFUL));
    __asm__ volatile("msr icc_igrpen1_el1, %0" :: "r"(1UL));
    __asm__ volatile("msr daifclr, #2");
}

static inline u64 gic_claim(void)
{
    u64 v;

    __asm__ volatile("mrs %0, icc_iar1_el1" : "=r"(v));
    return v;
}

static inline void gic_eoir(u64 intid)
{
    __asm__ volatile("msr icc_eoir1_el1, %0" :: "r"(intid));
}

#define VGICD_BASE PLAT_GUEST_GICD_IPA
#define VGICR_BASE PLAT_GUEST_GICR_IPA

#define GICD_CTLR       0x000u
#define GICD_TYPER      0x004u
/* SGIs and PPIs belong to the redistributor on GICv3. */
#define GICD_IGROUPR1   0x084u
#define GICD_ISENABLER1 0x104u
#define GICD_PIDR2      0xFFE8u

#define GICR_RD_CTLR    0x000u
#define GICR_RD_TYPER   0x008u
#define GICR_RD_WAKER   0x014u
#define GICR_SGI        0x10000u
#define GICR_IGROUPR0   0x080u
#define GICR_ISENABLER0 0x100u

/* Each vCPU has its own redistributor frame. */
static inline void gic_secondary_frame_init(unsigned int cpu)
{
    unsigned long base = VGICR_BASE + 0x20000UL * cpu;

    __asm__ volatile("msr daifset, #2");
    __asm__ volatile("str %w0, [%1]" :: "r"(0u),
                     "r"(base + GICR_RD_WAKER) : "memory");
    __asm__ volatile("str %w0, [%1]" :: "r"(0xFFFFFFFFu),
                     "r"(base + GICR_SGI + GICR_IGROUPR0) : "memory");
    __asm__ volatile("str %w0, [%1]" :: "r"((1u << 27) | 1u),
                     "r"(base + GICR_SGI + GICR_ISENABLER0) : "memory");
    __asm__ volatile("msr daifclr, #2");
}

static inline unsigned int vgicd_read(unsigned long off)
{
    unsigned long addr = VGICD_BASE + off;
    unsigned int v;

    __asm__ volatile("ldr %w0, [%1]" : "=r"(v) : "r"(addr));
    return v;
}

static inline void vgicd_write(unsigned long off, unsigned int v)
{
    unsigned long addr = VGICD_BASE + off;

    __asm__ volatile("str %w0, [%1]" :: "r"(v), "r"(addr) : "memory");
}

static inline unsigned int vgicr_read(unsigned long off)
{
    unsigned long addr = VGICR_BASE + off;
    unsigned int v;

    __asm__ volatile("ldr %w0, [%1]" : "=r"(v) : "r"(addr));
    return v;
}

static inline void vgicr_write(unsigned long off, unsigned int v)
{
    unsigned long addr = VGICR_BASE + off;

    __asm__ volatile("str %w0, [%1]" :: "r"(v), "r"(addr) : "memory");
}

static inline void gic_dist_init(void)
{
    if ((vgicd_read(GICD_PIDR2) & 0xF0u) != 0x30u) {
        puts_uart("gic FAIL: not v3\n");
        return;
    }
    if ((vgicd_read(GICD_TYPER) & 0x1Fu) == 0u) {
        puts_uart("gic FAIL: no spi\n");
        return;
    }
    if ((vgicr_read(GICR_RD_TYPER) & 0x10u) == 0u) {
        if (vgicr_read(0x20000u + 0xFFE8u) != 0x30u ||
            (vgicr_read(0x20000u + GICR_RD_TYPER) & 0x10u) == 0u) {
            puts_uart("gic FAIL: frame1\n");
            return;
        }
    }
    puts_uart("gicd v3 ok\n");

    vgicd_write(GICD_CTLR, 1u);
    vgicr_write(GICR_RD_CTLR, 1u);
    vgicr_write(GICR_RD_WAKER, 0u);
    (void)vgicr_read(GICR_RD_WAKER);

    vgicr_write(GICR_SGI + GICR_IGROUPR0, 0xFFFFFFFFu);
    vgicr_write(GICR_SGI + GICR_ISENABLER0, (1u << 27) | 1u);
    vgicd_write(GICD_IGROUPR1, 0xFFFFFFFFu);
    vgicd_write(GICD_ISENABLER1, (1u << 1) | (1u << 3));

    if ((vgicr_read(GICR_SGI + GICR_ISENABLER0) &
         ((1u << 27) | 1u)) != ((1u << 27) | 1u)) {
        puts_uart("gic FAIL: ppi27\n");
        return;
    }
    if (vgicd_read(GICD_ISENABLER1) != ((1u << 1) | (1u << 3))) {
        puts_uart("gic FAIL: spi\n");
        return;
    }
    if (vgicr_read(GICR_RD_WAKER) != 0u) {
        puts_uart("gic FAIL: waker\n");
        return;
    }
    puts_uart("gic on: 27 33 35\n");
}

#endif /* GUEST_GIC_H */
