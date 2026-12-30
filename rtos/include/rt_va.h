/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef RT_VA_H
#define RT_VA_H

#include "rt_mmu_defs.h"

#define AS_BLK_USER   1UL
#define AS_BLK_MMAP   6UL
#define AS_BLK_XSPACE 8UL
#define RT_USER_BASE   (RT_RAM_BASE + AS_BLK_USER * AS_BLOCK)
#define RT_USER_END    (RT_USER_BASE + AS_BLOCK)
#define RT_EXEC_BASE   (RT_RAM_BASE + AS_BLK_MMAP * AS_BLOCK)
#define RT_EXEC_END    (RT_EXEC_BASE + AS_BLOCK)
#define RT_XSPACE_BASE (RT_RAM_BASE + AS_BLK_XSPACE * AS_BLOCK)

/* A single access must fit wholly inside one window. */
static inline int rt_user_range(u64 a, u64 len)
{
    static const u64 starts[] = {RT_USER_BASE, RT_EXEC_BASE, RT_XSPACE_BASE};

    for (u32 i = 0; i < sizeof(starts) / sizeof(starts[0]); i++) {
        u64 end = starts[i] + AS_BLOCK;

        if (a >= starts[i] && a < end && len <= end - a)
            return 1;
    }
    return 0;
}

#endif
