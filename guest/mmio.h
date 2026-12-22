/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#ifndef GUEST_MMIO_H
#define GUEST_MMIO_H

/*
 * Use plain non-writeback loads and stores. Pre/post-indexed addressing can
 * leave ESR_EL2.ISV clear, preventing EL2 from identifying the target register.
 */
static inline unsigned char mmio_read8(unsigned long addr)
{
    unsigned int v;

    __asm__ volatile("ldrb %w0, [%1]" : "=r"(v) : "r"(addr));
    return (unsigned char)v;
}

static inline void mmio_write8(unsigned long addr, unsigned char v)
{
    __asm__ volatile("strb %w0, [%1]" :: "r"((unsigned int)v), "r"(addr) : "memory");
}

static inline unsigned int mmio_read32(unsigned long addr)
{
    unsigned int v;

    __asm__ volatile("ldr %w0, [%1]" : "=r"(v) : "r"(addr));
    return v;
}

static inline void mmio_write32(unsigned long addr, unsigned int v)
{
    __asm__ volatile("str %w0, [%1]" :: "r"(v), "r"(addr) : "memory");
}

static inline unsigned long long mmio_read64(unsigned long addr)
{
    unsigned long long v;

    __asm__ volatile("ldr %0, [%1]" : "=r"(v) : "r"(addr));
    return v;
}

static inline void mmio_write64(unsigned long addr, unsigned long long v)
{
    __asm__ volatile("str %0, [%1]" :: "r"(v), "r"(addr) : "memory");
}

#endif /* GUEST_MMIO_H */
