/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ARCH_ARM64_MM_STAGE2_RANGE_H
#define ARCH_ARM64_MM_STAGE2_RANGE_H

#include <stdbool.h>
#include <stdint.h>

#define STAGE2_PG_4K 0x1000UL

static inline bool stage2_guest_range(uint64_t pa, uint64_t size,
                                      uint64_t reserved_page)
{
    return pa < (1ULL << 48) && size <= (1ULL << 48) - pa &&
           (pa >= reserved_page + STAGE2_PG_4K || pa + size <= reserved_page);
}

#endif /* ARCH_ARM64_MM_STAGE2_RANGE_H */
