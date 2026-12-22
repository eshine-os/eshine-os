/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef RT_HRTIMER_HEAP_H
#define RT_HRTIMER_HEAP_H

#include <stddef.h>
#include "rt_timer.h"

struct rt_hrtimer_cpu {
    unsigned long lock;
    u64 next_sched_tick;
    u64 tick_period;
    struct rt_hrtimer *heap[RT_HRTIMER_MAX];
    u32 count;
    u32 online;
    u32 need_reprogram;
};

/* Min-heap helpers (caller holds hc->lock). */
static inline void heap_swap(struct rt_hrtimer_cpu *hc, u32 a, u32 b)
{
    struct rt_hrtimer *tmp = hc->heap[a];

    hc->heap[a] = hc->heap[b];
    hc->heap[b] = tmp;
    hc->heap[a]->heap_idx = a;
    hc->heap[b]->heap_idx = b;
}

static inline void heap_sift_up(struct rt_hrtimer_cpu *hc, u32 idx)
{
    while (idx > 0u) {
        u32 parent = (idx - 1u) >> 1;

        if (hc->heap[parent]->deadline_cycles <= hc->heap[idx]->deadline_cycles)
            break;
        heap_swap(hc, parent, idx);
        idx = parent;
    }
}

static inline void heap_sift_down(struct rt_hrtimer_cpu *hc, u32 idx)
{
    for (;;) {
        u32 left = (idx << 1) + 1u;
        u32 right = left + 1u;
        u32 smallest = idx;

        if (left < hc->count &&
            hc->heap[left]->deadline_cycles < hc->heap[smallest]->deadline_cycles)
            smallest = left;
        if (right < hc->count &&
            hc->heap[right]->deadline_cycles < hc->heap[smallest]->deadline_cycles)
            smallest = right;
        if (smallest == idx)
            break;
        heap_swap(hc, idx, smallest);
        idx = smallest;
    }
}

static inline int heap_push_locked(struct rt_hrtimer_cpu *hc,
                                   struct rt_hrtimer *ht)
{
    u32 idx;

    if (hc->count >= RT_HRTIMER_MAX)
        return -1;
    idx = hc->count++;
    hc->heap[idx] = ht;
    ht->heap_idx = idx;
    heap_sift_up(hc, idx);
    return 0;
}

static inline void heap_remove_locked(struct rt_hrtimer_cpu *hc,
                                      struct rt_hrtimer *ht)
{
    u32 idx = ht->heap_idx;
    u32 last;

    if (idx >= hc->count || hc->heap[idx] != ht)
        return;
    last = --hc->count;
    ht->heap_idx = RT_HRTIMER_NONE;
    if (idx != last) {
        hc->heap[idx] = hc->heap[last];
        hc->heap[idx]->heap_idx = idx;
        hc->heap[last] = NULL;
        if (idx > 0u &&
            hc->heap[idx]->deadline_cycles < hc->heap[(idx - 1u) >> 1]->deadline_cycles)
            heap_sift_up(hc, idx);
        else
            heap_sift_down(hc, idx);
    } else {
        hc->heap[last] = NULL;
    }
}

static inline struct rt_hrtimer *heap_pop_locked(struct rt_hrtimer_cpu *hc)
{
    struct rt_hrtimer *top = hc->heap[0];

    heap_remove_locked(hc, top);
    return top;
}

static inline void heap_rebuild_locked(struct rt_hrtimer_cpu *hc)
{
    u32 i;

    if (hc->count <= 1u)
        return;
    for (i = hc->count / 2u; i > 0u; i--)
        heap_sift_down(hc, i - 1u);
}

#endif /* RT_HRTIMER_HEAP_H */
