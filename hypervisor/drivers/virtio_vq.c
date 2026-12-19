/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "drivers/include/virtio_vq.h"
#include "kernel/include/util.h"
#include "kernel/include/vm.h"

/*
 * Shared bounded virtqueue helpers for EL2 VirtIO-MMIO (v1) devices.
 * Every ring address and descriptor buffer is validated against the owning
 * VM's Stage-2 private RAM window, and every descriptor chain traversal is
 * hard-capped at min(queue_size, VIRTQ_MAX_HOPS) to prevent circular chains
 * from hanging EL2.
 */

bool virtq_map(const struct eshine_vm *vm, u32 pfn, u32 num, u32 max_num,
               struct virtq_view *out)
{
    u64 base;
    u64 desc_sz, avail_sz, used_sz;
    u64 avail_ipa, used_ipa;
    void *desc, *avail, *used;

    if (!vm || !out || !pfn || !num || num > max_num || (num & (num - 1u)))
        return false;
    base = (u64)pfn << 12;
    desc_sz = 16UL * (u64)num;
    avail_sz = 6UL + 2UL * (u64)num;
    used_sz = 6UL + 8UL * (u64)num;
    avail_ipa = base + virtq_avail_off(num);
    used_ipa = base + virtq_used_off(num);
    if (avail_ipa < base || used_ipa < base)
        return false;

    desc = (void *)vm_ipa_to_pa(vm, base + virtq_desc_off(), desc_sz);
    avail = (void *)vm_ipa_to_pa(vm, avail_ipa, avail_sz);
    used = (void *)vm_ipa_to_pa(vm, used_ipa, used_sz);
    if (!desc || !avail || !used)
        return false;

    out->desc = (volatile struct vq_desc *)desc;
    out->avail = (volatile u16 *)avail;
    out->used = (volatile struct vq_used *)used;
    out->size = num;
    return true;
}

bool virtq_avail_pending(const struct virtq_view *q, u16 last_avail,
                         u16 *pending_out)
{
    u16 avail_idx, pending;

    if (!q || !pending_out || !q->avail || !q->size)
        return false;
    avail_idx = q->avail[1];
    pending = (u16)(avail_idx - last_avail);
    if (pending > q->size)
        return false;
    __asm__ volatile("dmb ishld" ::: "memory");
    *pending_out = pending;
    return true;
}

bool virtq_pop_head(const struct virtq_view *q, u16 avail_pos, u16 *head_out)
{
    u16 head;

    if (!q || !head_out || !q->avail || !q->size)
        return false;
    head = q->avail[2u + (avail_pos & (q->size - 1u))];
    if (head >= q->size)
        return false;
    *head_out = head;
    return true;
}

static u32 hop_limit(const struct virtq_view *q)
{
    return q->size < VIRTQ_MAX_HOPS ? q->size : VIRTQ_MAX_HOPS;
}

bool virtq_chain_copy_from_guest(const struct eshine_vm *vm,
                                 const struct virtq_view *q, u16 head,
                                 u8 *dst, u32 max_len, u32 *out_len)
{
    u32 max_hops = hop_limit(q);
    u32 total = 0;
    u16 idx = head;

    if (!vm || !q || !dst || !out_len || head >= q->size)
        return false;

    for (u32 hop = 0; hop < max_hops; hop++) {
        struct vq_desc d = q->desc[idx];

        if (d.flags & (VIRTQ_DESC_F_WRITE | VIRTQ_DESC_F_INDIRECT))
            return false;
        if (d.len > max_len - total)
            return false;
        if (d.len > 0) {
            const u8 *src = (const u8 *)vm_ipa_to_pa(vm, d.addr, d.len);
            if (!src)
                return false;
            memcpy(dst + total, src, d.len);
            total += d.len;
        }
        if (!(d.flags & VIRTQ_DESC_F_NEXT)) {
            *out_len = total;
            return true;
        }
        if (d.next >= q->size)
            return false;
        idx = d.next;
    }
    /* Exceeded hop cap (malicious circular or oversized chain). */
    return false;
}

bool virtq_chain_copy_to_guest(const struct eshine_vm *vm,
                               const struct virtq_view *q, u16 head,
                               const u8 *src, u32 len, u32 *written_out)
{
    u32 max_hops = hop_limit(q);
    u32 written = 0;
    u16 idx = head;

    if (!vm || !q || !written_out || head >= q->size || (len > 0 && !src))
        return false;

    for (u32 hop = 0; hop < max_hops; hop++) {
        struct vq_desc d = q->desc[idx];
        u32 chunk;

        if (!(d.flags & VIRTQ_DESC_F_WRITE) ||
            (d.flags & VIRTQ_DESC_F_INDIRECT))
            return false;
        if (d.len > 0) {
            u8 *dst = (u8 *)vm_ipa_to_pa(vm, d.addr, d.len);
            if (!dst)
                return false;
            chunk = len - written;
            if (chunk > d.len)
                chunk = d.len;
            if (chunk > 0) {
                memcpy(dst, src + written, chunk);
                written += chunk;
            }
        }
        if (!(d.flags & VIRTQ_DESC_F_NEXT)) {
            *written_out = written;
            return true;
        }
        if (d.next >= q->size)
            return false;
        idx = d.next;
    }
    return false;
}

bool virtq_chain_fill_guest(const struct eshine_vm *vm,
                            const struct virtq_view *q, u16 head,
                            u32 max_len,
                            void (*fill_fn)(u8 *dst, u32 len, void *ctx),
                            void *ctx, u32 *written_out)
{
    u32 max_hops = hop_limit(q);
    u32 written = 0;
    u16 idx = head;

    if (!vm || !q || !fill_fn || !written_out || head >= q->size)
        return false;

    for (u32 hop = 0; hop < max_hops; hop++) {
        struct vq_desc d = q->desc[idx];
        u32 chunk;

        if (!(d.flags & VIRTQ_DESC_F_WRITE) ||
            (d.flags & VIRTQ_DESC_F_INDIRECT))
            return false;
        if (d.len > 0) {
            u8 *dst = (u8 *)vm_ipa_to_pa(vm, d.addr, d.len);
            if (!dst)
                return false;
            chunk = max_len - written;
            if (chunk > d.len)
                chunk = d.len;
            if (chunk > 0) {
                fill_fn(dst, chunk, ctx);
                written += chunk;
            }
        }
        if (!(d.flags & VIRTQ_DESC_F_NEXT)) {
            *written_out = written;
            return true;
        }
        if (d.next >= q->size)
            return false;
        idx = d.next;
    }
    return false;
}

void virtq_push_used(const struct virtq_view *q, u16 head, u32 len)
{
    u16 index = q->used->idx;
    u32 slot = index & (q->size - 1u);

    q->used->e[slot].id = head;
    q->used->e[slot].len = len;
    __asm__ volatile("dmb ishst" ::: "memory");
    q->used->idx = (u16)(index + 1u);
}
