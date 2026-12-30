/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef RT_FRAME_H
#define RT_FRAME_H

/* Word indices in the saved AArch64 context. Slot 3 is padding. */
#define RT_FRAME_ELR  0
#define RT_FRAME_SPSR 1
#define RT_FRAME_X(n) ((n) == 0 ? 2 : 3 + (n))
#define RT_FRAME_WORDS 34
#define RT_FRAME_BYTES (RT_FRAME_WORDS * 8)

#ifndef __ASSEMBLER__
_Static_assert(RT_FRAME_X(30) + 1 == RT_FRAME_WORDS &&
               RT_FRAME_BYTES % 16 == 0, "invalid switch frame");

static inline void rt_child_frame(u64 *dst, const u64 *src, u64 result)
{
    for (u32 i = 0; i < RT_FRAME_WORDS; i++)
        dst[i] = src[i];
    dst[RT_FRAME_X(0)] = result;
}
#endif

#endif
