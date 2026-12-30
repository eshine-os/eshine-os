/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef RT_EXEC_H
#define RT_EXEC_H

#include "rt_elf.h"
#include "rt_mmu_defs.h"

#define RT_EXEC_BASE (RT_RAM_BASE + 0x00C00000UL)
#define RT_EXEC_END  (RT_EXEC_BASE + AS_BLOCK)

/* Keep the static userland linker window in sync. */
_Static_assert(RT_EXEC_BASE == 0x40C00000UL && RT_EXEC_END == 0x40E00000UL,
               "update userland/linker.lds for the new exec window");

/* Until commit, only EL1 can reach these pages through the pool alias. */
struct rt_exec_image {
    u64 *pages;
    struct {
        u64 start, end;
        u32 prot;
    } ranges[RT_ELF_PHMAX + 1];
    u32 count;
    u32 npages;
};

static inline u32 rt_exec_index(u64 va)
{
    return (u32)((va - RT_EXEC_BASE) / AS_PAGE);
}

int rt_as_exec_install(struct rt_proc *p, const struct rt_exec_image *image);

#endif
