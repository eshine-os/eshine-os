/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_SPINLOCK_H
#define ESHINE_SPINLOCK_H

#include <stdbool.h>
#include "kernel/include/types.h"

/* All lock words are aligned 64-bit objects. Event waiters need SEV
 * on the matching release. Polling locks yield without sending events. */
static inline u64 el2_spin_acquire(volatile void *word, bool irq_only, bool event)
{
    u64 flags;

    __asm__ volatile("mrs %0, daif" : "=r"(flags) :: "memory");
    if (irq_only)
        __asm__ volatile("msr daifset, #2" ::: "memory");
    else
        __asm__ volatile("msr daifset, #0xf" ::: "memory");
    for (;;) {
        u64 old;
        u32 failed;

        __asm__ volatile("ldaxr %0, [%1]" : "=r"(old) : "r"(word) : "memory");
        if (!old) {
            __asm__ volatile("stxr %w0, %2, [%1]" : "=&r"(failed)
                             : "r"(word), "r"(1UL) : "memory");
            if (!failed)
                return flags;
            continue;
        }
        if (event)
            __asm__ volatile("wfe");
        else
            __asm__ volatile("yield");
    }
}

static inline void el2_spin_release(volatile void *word, u64 flags, bool event)
{
    __asm__ volatile("stlr xzr, [%0]" :: "r"(word) : "memory");
    if (event)
        __asm__ volatile("sev" ::: "memory");
    __asm__ volatile("msr daif, %0" :: "r"(flags) : "memory");
}

#endif
