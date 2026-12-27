/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_IO_RING_H
#define ESHINE_IO_RING_H
#include <stdbool.h>
#include "kernel/include/types.h"

/* IHI 0070: index plus one wrap bit. Upper bits (CERROR, OVFLG)
 * must never be folded into a successful completion. */
static inline u32 smmu_next(u32 p)
{
    return (p + 1U) & 127U;
}

static inline bool smmu_full(u32 producer, u32 consumer)
{
    return (producer ^ consumer) == 64U;
}

/* IHI 0069: 4 KiB CBASER, 32-byte commands, one slot left empty.
 * CREADR.Stalled is bit zero, not part of the byte offset. */
static inline u32 its_next(u32 offset)
{
    return (offset + 32U) & 4095U;
}

static inline bool its_full(u32 writer, u64 reader)
{
    return its_next(writer) == reader;
}

enum io_progress { IO_PENDING, IO_DONE, IO_ERROR };

static inline enum io_progress io_progress(u64 seen, u32 old, u32 next)
{
    return seen == next ? IO_DONE : seen == old ? IO_PENDING : IO_ERROR;
}
#endif
