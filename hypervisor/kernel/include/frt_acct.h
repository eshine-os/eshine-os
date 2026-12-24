/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef KERNEL_FRT_ACCT_H
#define KERNEL_FRT_ACCT_H

#include <stdbool.h>
#include <stdint.h>

struct vm_frt {
    unsigned long lock;
    uint64_t budget_ticks;
    uint64_t budget_cycles;
    uint64_t used_ticks;
    uint64_t used_cycles;
    uint64_t last_used_cycles;
    uint64_t throttled;
    uint64_t frame_id;
    bool throttled_frame;
};

static inline void frt_sync_frame_locked(struct vm_frt *f, uint64_t cur_frame)
{
    if (cur_frame == f->frame_id)
        return;
    if (cur_frame == f->frame_id + 1UL)
        f->last_used_cycles = f->used_cycles;
    else
        f->last_used_cycles = 0UL;
    f->frame_id = cur_frame;
    f->used_ticks = 0UL;
    f->used_cycles = 0UL;
    f->throttled_frame = false;
}

static inline bool frt_charge_locked(struct vm_frt *f, uint64_t start,
                                     uint64_t now, uint64_t tick_cyc,
                                     uint64_t frame_cyc, bool is_tick)
{
    uint64_t cur_frame, frame_start, delta = 0UL;
    uint64_t cyc_ticks;
    bool exhausted;

    if (!tick_cyc || !frame_cyc)
        return false;
    cur_frame = now / frame_cyc;
    frame_start = cur_frame * frame_cyc;
    if (start < frame_start) {
        /* Attribute pre-boundary cycles to the departing adjacent frame. */
        if (cur_frame == f->frame_id + 1UL) {
            uint64_t prev_delta = frame_start - start;
            uint64_t pt;

            f->used_cycles += prev_delta;
            pt = f->used_cycles / tick_cyc;
            if (pt > f->used_ticks)
                f->used_ticks = pt;
        }
        frt_sync_frame_locked(f, cur_frame);
        delta = now - frame_start;
    } else {
        frt_sync_frame_locked(f, cur_frame);
        if (now > start)
            delta = now - start;
    }
    f->used_cycles += delta;
    cyc_ticks = f->used_cycles / tick_cyc;
    if (is_tick && delta >= (tick_cyc >> 1)) {
        uint64_t next_ticks = f->used_ticks + 1UL;

        f->used_ticks = (cyc_ticks > next_ticks) ? cyc_ticks : next_ticks;
    } else if (cyc_ticks > f->used_ticks) {
        f->used_ticks = cyc_ticks;
    }
    /* Dedicated slots account runtime without throttling. */
    if (!f->budget_ticks)
        return false;
    exhausted = (f->used_ticks >= f->budget_ticks ||
                 f->used_cycles >= f->budget_cycles);
    if (exhausted && !f->throttled_frame) {
        f->throttled_frame = true;
        f->throttled++;
    }
    return exhausted;
}

#endif /* KERNEL_FRT_ACCT_H */
