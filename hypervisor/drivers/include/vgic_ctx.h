/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
/*
 * Pure C11 GICv3 virtual CPU interface context contract (Arm IHI 0069).
 * Shared between EL2 (gicv3.c) and host unit tests (tests/unit/main.c).
 *
 * Register lifecycle contract (per Arm IHI 0069):
 *   Register                HW Reset   Host Idle  vCPU Create/Reset  Save           Restore
 *   ----------------------  ---------  ---------  -----------------  -------------  -------------
 *   ICH_VTR_EL2 (RO)        impl-def   read-only  n/a                n/a            query caps
 *   ICH_HCR_EL2             0x0 (En=0) 0x0 (En=0) n/a (per-pCPU)     harvest EOIcnt En | MI bits
 *                                                                    then write 0x0
 *   ICH_VMCR_EL2            UNKNOWN    0x0        VGIC_VMCR_RESET    save -> v->vmcr load v->vmcr
 *                                                 (0x0)              then write 0x0
 *   ICH_AP0R<0..N-1>_EL2    0x0        0x0        VGIC_AP_RESET      save -> v->ap0r load v->ap0r
 *   (N = nr_aprs)                                 (0x0)              then write 0x0
 *   ICH_AP1R<0..N-1>_EL2    0x0        0x0        VGIC_AP_RESET      save -> v->ap1r load v->ap1r
 *   (N = nr_aprs)                                 (0x0)              then write 0x0
 *   ICH_LR<0..L-1>_EL2      0x0        0x0        VGIC_LR_RESET      save -> v->lrs  load v->lrs
 *   (L = nr_lrs)                                  (0x0)              then write 0x0
 *   sw pend_q & counters    n/a        per-vCPU   zeroed             retained       priority drain
 *
 * Priority register group count (Arm IHI 0069, derived from ICH_VTR_EL2.PREbits):
 *   PREbits field  Impl bits  ICH_AP0R / ICH_AP1R count
 *   -------------  ---------  -------------------------
 *   4 (0b100)      5 bits     1 (APxR0 only)
 *   5 (0b101)      6 bits     2 (APxR0..1)
 *   6 (0b110)      7 bits     4 (APxR0..3)
 *   Accessing APxR<n> with n >= nr_aprs is architecturally UNDEFINED.
 *
 * Shared-pCPU vs dedicated-pCPU applicability (G7):
 *   - Shared pCPU (e.g. 4c pCPU0 hosting VM0.v0 + VM1.v0): full save/restore
 *     and hardware scrubbing of HCR/VMCR/AP0R/AP1R/LR on every exit/entry is
 *     mandatory to prevent active-priority, running-priority, or LR leakage
 *     between domains.
 *   - Dedicated pCPU (e.g. 8c4g pCPU1/2/4/5, pCPU3): the same save/restore
 *     and scrub contract runs uniformly on exit to EL2 so VM teardown/reset,
 *     host diagnostics, and future migration never observe stale guest state.
 */
#ifndef ESHINE_VGIC_CTX_H
#define ESHINE_VGIC_CTX_H

#include <stdbool.h>
#include "kernel/include/types.h"
#include "drivers/include/vgic.h"

#define VGIC_MAX_APRS           4u
#define VGIC_PEND_Q_MASK        (VGIC_PEND_Q_CAP - 1u)

#define ICH_VTR_LISTREGS_MASK   0x1FUL
#define ICH_VTR_PREBITS_SHIFT   26u
#define ICH_VTR_PREBITS_MASK    0x7UL
#define ICH_VTR_PRIBITS_SHIFT   29u
#define ICH_VTR_PRIBITS_MASK    0x7UL

#define ICH_HCR_EN              (1UL << 0)
#define ICH_HCR_UIE             (1UL << 1)
#define ICH_HCR_LRENPIE         (1UL << 2)
#define ICH_HCR_NPIE            (1UL << 3)
#define ICH_HCR_MI_MASK         (ICH_HCR_UIE | ICH_HCR_LRENPIE | ICH_HCR_NPIE)
#define ICH_HCR_EOICOUNT_SHIFT  27u
#define ICH_HCR_EOICOUNT_MASK   (0x1FUL << ICH_HCR_EOICOUNT_SHIFT)

#define ICH_MISR_EOI            (1UL << 0)
#define ICH_MISR_U              (1UL << 1)
#define ICH_MISR_LRENP          (1UL << 2)
#define ICH_MISR_NP             (1UL << 3)

#define ICH_VMCR_VENG0          (1UL << 0)
#define ICH_VMCR_VENG1          (1UL << 1)
#define ICH_VMCR_VEOIM          (1UL << 9)
#define ICH_VMCR_VPMR_SHIFT     24u

#define ICH_LR_GROUP1           (1UL << 60)
#define ICH_LR_HW               (1UL << 61)
#define ICH_LR_PENDING          (1UL << 62)
#define ICH_LR_ACTIVE           (1UL << 63)
#define ICH_LR_STATE_SHIFT      62u
#define ICH_LR_STATE_MASK       (3UL << ICH_LR_STATE_SHIFT)
#define ICH_LR_PRIO_SHIFT       48u
#define ICH_LR_PRIO_MASK        0xFFUL

#define VGIC_VMCR_RESET         0UL
#define VGIC_HCR_HOST_IDLE      0UL
#define VGIC_AP_RESET           0U
#define VGIC_LR_RESET           0UL

static inline u32 vgic_vtr_nr_lrs(u64 vtr)
{
    u32 n = (u32)(vtr & ICH_VTR_LISTREGS_MASK) + 1u;

    return n > VGIC_MAX_LRS ? VGIC_MAX_LRS : n;
}

static inline u32 vgic_vtr_pre_bits(u64 vtr)
{
    return (u32)((vtr >> ICH_VTR_PREBITS_SHIFT) & ICH_VTR_PREBITS_MASK) + 1u;
}

static inline u32 vgic_vtr_pri_bits(u64 vtr)
{
    return (u32)((vtr >> ICH_VTR_PRIBITS_SHIFT) & ICH_VTR_PRIBITS_MASK) + 1u;
}

static inline u32 vgic_vtr_nr_aprs(u64 vtr)
{
    u32 pre = vgic_vtr_pre_bits(vtr);

    if (pre >= 7u)
        return 4u;
    if (pre == 6u)
        return 2u;
    return 1u;
}

static inline u32 vgic_hcr_eoi_count(u64 hcr)
{
    return (u32)((hcr & ICH_HCR_EOICOUNT_MASK) >> ICH_HCR_EOICOUNT_SHIFT);
}

static inline u64 vgic_hcr_disarm_mi(u64 hcr, bool has_guest)
{
    return has_guest ? (hcr & ~ICH_HCR_MI_MASK) : VGIC_HCR_HOST_IDLE;
}

static inline u32 vgic_lr_state(u64 lr)
{
    return (u32)((lr >> ICH_LR_STATE_SHIFT) & 3UL);
}

static inline u8 vgic_lr_prio(u64 lr)
{
    return (u8)((lr >> ICH_LR_PRIO_SHIFT) & ICH_LR_PRIO_MASK);
}

static inline u32 vgic_lr_vintid(u64 lr)
{
    return (u32)lr;
}

struct vgic_pend_refs {
    u64 *q;
    u16 *head;
    u16 *tail;
    u16 *count;
    u16 *peak;
    u64 *enq;
    u64 *drop;
};

static inline bool vgic_pend_contains(const struct vgic_pend_refs *pq, u32 vintid)
{
    u32 k;

    for (k = 0; k < *pq->count; k++) {
        u32 idx = (*pq->head + k) & VGIC_PEND_Q_MASK;

        if (vgic_lr_vintid(pq->q[idx]) == vintid)
            return true;
    }
    return false;
}

static inline void vgic_pend_push(struct vgic_pend_refs *pq, u64 lr, bool count_enq)
{
    if (vgic_pend_contains(pq, vgic_lr_vintid(lr)))
        return;
    if (*pq->count >= VGIC_PEND_Q_CAP) {
        (*pq->drop)++;
        return;
    }
    pq->q[*pq->tail] = lr;
    *pq->tail = (u16)((*pq->tail + 1u) & VGIC_PEND_Q_MASK);
    (*pq->count)++;
    if (count_enq) {
        (*pq->enq)++;
        if (*pq->count > *pq->peak)
            *pq->peak = *pq->count;
    }
}

static inline void vgic_pend_push_front(struct vgic_pend_refs *pq, u64 lr)
{
    if (*pq->count >= VGIC_PEND_Q_CAP) {
        (*pq->drop)++;
        return;
    }
    *pq->head = (u16)((*pq->head + VGIC_PEND_Q_CAP - 1u) & VGIC_PEND_Q_MASK);
    pq->q[*pq->head] = lr;
    (*pq->count)++;
}

static inline void vgic_pend_remove_at(struct vgic_pend_refs *pq, u32 k)
{
    u32 n = *pq->count;
    u32 i;

    if (k >= n)
        return;
    for (i = k; i + 1u < n; i++) {
        u32 dst = (*pq->head + i) & VGIC_PEND_Q_MASK;
        u32 src = (*pq->head + i + 1u) & VGIC_PEND_Q_MASK;

        pq->q[dst] = pq->q[src];
    }
    *pq->count = (u16)(n - 1u);
    *pq->tail = (u16)((*pq->head + *pq->count) & VGIC_PEND_Q_MASK);
}

static inline void vgic_pend_remove_intid(struct vgic_pend_refs *pq, u32 vintid)
{
    u32 n = *pq->count;
    u32 k;

    for (k = 0; k < n; k++) {
        u64 lr = pq->q[*pq->head];

        *pq->head = (u16)((*pq->head + 1u) & VGIC_PEND_Q_MASK);
        (*pq->count)--;
        if (vgic_lr_vintid(lr) != vintid) {
            pq->q[*pq->tail] = lr;
            *pq->tail = (u16)((*pq->tail + 1u) & VGIC_PEND_Q_MASK);
            (*pq->count)++;
        }
    }
}

/*
 * Try to load or merge a virtual interrupt into the LR array.
 * Returns:
 *   1  if loaded into a free LR or merged with an existing LR for the same vINTID,
 *   0  if all LRs are occupied by other interrupts,
 *  -1  if a hardware-backed LR with the same vINTID is currently Active.
 */
static inline int vgic_hw_try_load(u64 *hw_lrs, u32 nr_lrs, u64 lr)
{
    u32 vintid = vgic_lr_vintid(lr);
    u32 free_slot = nr_lrs;
    u32 i;

    for (i = 0; i < nr_lrs; i++) {
        u64 cur = hw_lrs[i];
        u32 st = vgic_lr_state(cur);

        if (st == 0u) {
            if (free_slot == nr_lrs)
                free_slot = i;
        } else if (vgic_lr_vintid(cur) == vintid) {
            if (st == 1u || st == 3u)
                return 1;
            if (!(cur & ICH_LR_HW) && !(lr & ICH_LR_HW)) {
                hw_lrs[i] = cur | ICH_LR_PENDING;
                return 1;
            }
            return -1;
        }
    }
    if (free_slot < nr_lrs) {
        hw_lrs[free_slot] = lr;
        return 1;
    }
    return 0;
}

/*
 * Priority-aware drain of the software pending queue into hardware LRs.
 * Equal-priority entries stay FIFO. Higher-priority pending entries may swap
 * only with Pending-only (state 0b01) LRs; Active (0b10) and Pending+Active
 * (0b11) LRs are never evicted.
 */
static inline void vgic_drain_lrs(struct vgic_pend_refs *pq,
                                  u64 *hw_lrs, u32 nr_lrs)
{
    u32 max_iters = VGIC_PEND_Q_CAP + VGIC_MAX_LRS;
    u32 iter;

    for (iter = 0; iter < max_iters && *pq->count > 0u; iter++) {
        u32 n = *pq->count;
        u32 k, i;
        bool handled = false;
        u32 best_k = n;
        u8 best_prio = 0xFFu;
        u32 free_slot = nr_lrs;

        /* First deduplicate or merge any entry matching a non-HW-active LR. */
        for (k = 0; k < n; k++) {
            u32 idx = (*pq->head + k) & VGIC_PEND_Q_MASK;
            u64 lr = pq->q[idx];
            u32 vintid = vgic_lr_vintid(lr);
            bool blocked = false;
            bool merged = false;

            for (i = 0; i < nr_lrs; i++) {
                u64 cur = hw_lrs[i];
                u32 st = vgic_lr_state(cur);

                if (st == 0u || vgic_lr_vintid(cur) != vintid)
                    continue;
                if (st == 1u || st == 3u) {
                    merged = true;
                } else if (!(cur & ICH_LR_HW) && !(lr & ICH_LR_HW)) {
                    hw_lrs[i] = cur | ICH_LR_PENDING;
                    merged = true;
                } else {
                    blocked = true;
                }
                break;
            }
            if (merged) {
                vgic_pend_remove_at(pq, k);
                handled = true;
                break;
            }
            if (!blocked) {
                u8 prio = vgic_lr_prio(lr);

                if (best_k == n || prio < best_prio) {
                    best_k = k;
                    best_prio = prio;
                }
            }
        }
        if (handled)
            continue;
        if (best_k == n)
            break;

        for (i = 0; i < nr_lrs; i++) {
            if (vgic_lr_state(hw_lrs[i]) == 0u) {
                free_slot = i;
                break;
            }
        }
        {
            u32 best_idx = (*pq->head + best_k) & VGIC_PEND_Q_MASK;
            u64 best_lr = pq->q[best_idx];

            if (free_slot < nr_lrs) {
                hw_lrs[free_slot] = best_lr;
                vgic_pend_remove_at(pq, best_k);
                continue;
            }

            /* All LRs full: consider swapping with lowest-urgency Pending-only LR. */
            u32 worst_slot = nr_lrs;
            u8 worst_prio = 0u;

            for (i = 0; i < nr_lrs; i++) {
                if (vgic_lr_state(hw_lrs[i]) != 1u)
                    continue;
                u8 prio = vgic_lr_prio(hw_lrs[i]);

                if (worst_slot == nr_lrs || prio >= worst_prio) {
                    worst_slot = i;
                    worst_prio = prio;
                }
            }
            if (worst_slot < nr_lrs && best_prio < worst_prio) {
                u64 evicted = hw_lrs[worst_slot];

                hw_lrs[worst_slot] = best_lr;
                vgic_pend_remove_at(pq, best_k);
                vgic_pend_push_front(pq, evicted);
                continue;
            }
            break;
        }
    }
}

/*
 * Program ICH_HCR_EL2 maintenance interrupt enables so MI fires when LR space
 * opens up, while guaranteeing ICH_MISR_EL2 == 0 right now (no MI storm).
 */
static inline u64 vgic_compute_hcr(const u64 *hw_lrs, u32 nr_lrs, u16 pend_count)
{
    u32 pending = 0, active = 0, i;
    u64 hcr = ICH_HCR_EN;

    if (pend_count > 0u) {
        for (i = 0; i < nr_lrs; i++) {
            u32 st = vgic_lr_state(hw_lrs[i]);

            if (st == 1u || st == 3u)
                pending++;
            else if (st == 2u)
                active++;
        }
        if (pending > 0u)
            hcr |= ICH_HCR_NPIE;
        else if (active > 1u)
            hcr |= ICH_HCR_UIE;
    }
    return hcr;
}

#endif /* ESHINE_VGIC_CTX_H */
