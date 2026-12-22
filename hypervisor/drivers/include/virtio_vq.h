/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_VIRTIO_VQ_H
#define ESHINE_VIRTIO_VQ_H

#include <stdbool.h>
#include "kernel/include/types.h"

struct eshine_vm;

#define VIRTQ_PAGE_SIZE      4096UL
#define VIRTQ_MAX_HOPS       16u

#define VIRTQ_DESC_F_NEXT     0x01u
#define VIRTQ_DESC_F_WRITE    0x02u
#define VIRTQ_DESC_F_INDIRECT 0x04u

struct vq_desc {
    u64 addr;
    u32 len;
    u16 flags;
    u16 next;
};

struct vq_used {
    u16 flags;
    u16 idx;
    struct { u32 id; u32 len; } e[];
};

struct virtq_state {
    u32 pfn;
    u32 num;
    u16 last_avail;
};

struct virtq_view {
    volatile struct vq_desc *desc;
    volatile u16 *avail;
    volatile struct vq_used *used;
    u32 size;
};

static inline u64 virtio_spin_lock(unsigned long *word)
{
    u64 daif;

    __asm__ volatile("mrs %0, daif" : "=r"(daif));
    __asm__ volatile("msr daifset, #0xf" ::: "memory");
    for (;;) {
        unsigned long value;
        unsigned int busy;

        __asm__ volatile("ldaxr %0, [%1]" : "=r"(value)
                         : "r"(word) : "memory");
        if (!value) {
            __asm__ volatile("stxr %w0, %1, [%2]" : "=&r"(busy)
                             : "r"(1UL), "r"(word) : "memory");
            if (!busy)
                return daif;
        }
        __asm__ volatile("yield");
    }
}

static inline void virtio_spin_unlock(unsigned long *word, u64 daif)
{
    __asm__ volatile("stlr %0, [%1]" :: "r"(0UL), "r"(word) : "memory");
    __asm__ volatile("msr daif, %0" :: "r"(daif) : "memory");
}

static inline bool virtq_size_valid(u32 num, u32 limit)
{
    return num && num <= limit && !(num & (num - 1u));
}

static inline u64 virtq_desc_off(void)     { return 0UL; }
static inline u64 virtq_avail_off(u32 num) { return 16UL * (u64)num; }
static inline u64 virtq_used_off(u32 num)
{
    return (virtq_avail_off(num) + 6UL + 2UL * (u64)num +
            (VIRTQ_PAGE_SIZE - 1UL)) & ~(VIRTQ_PAGE_SIZE - 1UL);
}

bool virtq_map(const struct eshine_vm *vm, u32 pfn, u32 num, u32 max_num,
               struct virtq_view *out);
bool virtq_avail_pending(const struct virtq_view *q, u16 last_avail,
                         u16 *pending_out);
bool virtq_pop_head(const struct virtq_view *q, u16 avail_pos, u16 *head_out);
bool virtq_chain_copy_from_guest(const struct eshine_vm *vm,
                                 const struct virtq_view *q, u16 head,
                                 u8 *dst, u32 max_len, u32 *out_len);
bool virtq_chain_copy_to_guest(const struct eshine_vm *vm,
                               const struct virtq_view *q, u16 head,
                               const u8 *src, u32 len, u32 *written_out);
bool virtq_chain_fill_guest(const struct eshine_vm *vm,
                            const struct virtq_view *q, u16 head,
                            u32 max_len,
                            void (*fill_fn)(u8 *dst, u32 len, void *ctx),
                            void *ctx, u32 *written_out);
void virtq_push_used(const struct virtq_view *q, u16 head, u32 len);

#endif /* ESHINE_VIRTIO_VQ_H */
