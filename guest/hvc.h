/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#ifndef GUEST_HVC_H
#define GUEST_HVC_H

typedef unsigned long long u64;

#define HVC_CLOBBERS "x1","x2","x3","x4","x5","x6","x7","x8","x9", \
                     "x10","x11","x12","x13","x14","x15","x16","x17"

static inline void hvc_yield(void)
{
    register u64 x0 __asm__("x0") = 0;

    __asm__ volatile("hvc #2" : "+r"(x0) :: "memory", HVC_CLOBBERS);
    (void)x0;
}

/* Release the console so the host can route input again. */
static inline void hvc_host(void)
{
    register u64 x0 __asm__("x0") = 0;

    __asm__ volatile("hvc #4" : "+r"(x0) :: "memory", HVC_CLOBBERS);
    (void)x0;
}

static inline void hvc_exit(void)
{
    __asm__ volatile("hvc #1" ::: "memory");
    __builtin_unreachable();
}

static inline u64 hvc_fg(void)
{
    register u64 x0 __asm__("x0") = 0;

    __asm__ volatile("hvc #5" : "+r"(x0) :: "memory", HVC_CLOBBERS);
    return x0;
}

#endif /* GUEST_HVC_H */
