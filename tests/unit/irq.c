/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include "utest.h"
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "kernel/include/types.h"
#include "arch/arm64/include/mm.h"
#include "hypervisor/drivers/include/vgic_ctx.h"
#include "hypervisor/kernel/include/exc_policy.h"

void exc_policy(void)
{
    /* Preserve existing err_class ABI values (Gate 61 CRC32 pins timeout=3). */
    CHECK(ERR_VWDG_TIMEOUT == 3);
    CHECK(ERR_UNSUPPORTED_EXEC == 9);

    /* Lower-EL execution state support matrix: AArch64 EL0/EL1 only. */
    CHECK(exc_lower_el_supported(0U, true));
    CHECK(exc_lower_el_supported(1U, true));
    CHECK(!exc_lower_el_supported(0U, false));
    CHECK(!exc_lower_el_supported(1U, false));
    CHECK(!exc_lower_el_supported(2U, true));
    CHECK(!exc_lower_el_supported(2U, false));
    CHECK(!exc_lower_el_supported(3U, true));
    CHECK(!exc_lower_el_supported(3U, false));

    /* SPSR_EL2.M[4] identifies AArch32 execution state on 0x400/0x480/0x580. */
    CHECK(!exc_spsr_is_aarch32(0x0UL));
    CHECK(!exc_spsr_is_aarch32(0x4UL));
    CHECK(!exc_spsr_is_aarch32(0x5UL));
    CHECK(!exc_spsr_is_aarch32(0x3c5UL));
    CHECK(exc_spsr_is_aarch32(0x10UL));
    CHECK(exc_spsr_is_aarch32(0x13UL));
    CHECK(exc_spsr_is_aarch32(0x30UL));
    CHECK(exc_spsr_is_aarch32(0x1fUL));

    /* All 16 vector slots must be named, classified, and guarded on !cur_vcpu. */
    for (u32 slot = 0U; slot < EXC_SLOT_COUNT; slot++) {
        struct exc_slot_policy with_v = exc_slot_policy_get(slot, true);
        struct exc_slot_policy no_v = exc_slot_policy_get(slot, false);

        CHECK(with_v.name != NULL && with_v.name[0] != '\0');
        CHECK(!strcmp(exc_slot_name(slot), with_v.name));
        CHECK(!strcmp(no_v.name, with_v.name));
        CHECK(no_v.has_esr == with_v.has_esr);
        CHECK(no_v.has_far == with_v.has_far);
        if (with_v.owner == EXC_OWNER_GUEST) {
            CHECK(no_v.owner == EXC_OWNER_EL2);
            CHECK(no_v.disp == EXC_DISP_EL2_FATAL);
            CHECK(no_v.fault_class == ERR_INTERNAL);
        } else {
            CHECK(no_v.owner == EXC_OWNER_EL2);
            CHECK(no_v.disp == with_v.disp);
        }
    }

    /* Check FIQ slots remain EL2 fatal (HCR_EL2.FMO == 0). */
    const u32 fiq_slots[] = {
        EXC_SLOT_CUR_SP0_FIQ, EXC_SLOT_CUR_SPX_FIQ,
        EXC_SLOT_LOWER_A64_FIQ, EXC_SLOT_LOWER_A32_FIQ,
    };
    for (u32 i = 0U; i < 4U; i++) {
        struct exc_slot_policy p = exc_slot_policy_get(fiq_slots[i], true);
        CHECK(p.owner == EXC_OWNER_EL2 && p.disp == EXC_DISP_EL2_FATAL);
        CHECK(!p.has_esr && !p.has_far);
    }

    /* Check AArch32 guest fault attribution and ESR/FAR validity flags. */
    struct exc_slot_policy a32_sync = exc_slot_policy_get(EXC_SLOT_LOWER_A32_SYNC, true);
    CHECK(a32_sync.owner == EXC_OWNER_GUEST &&
          a32_sync.disp == EXC_DISP_GUEST_FAULT_UNSUP &&
          a32_sync.fault_class == ERR_UNSUPPORTED_EXEC &&
          a32_sync.has_esr && a32_sync.has_far);

    struct exc_slot_policy a32_irq = exc_slot_policy_get(EXC_SLOT_LOWER_A32_IRQ, true);
    CHECK(a32_irq.owner == EXC_OWNER_GUEST &&
          a32_irq.disp == EXC_DISP_GUEST_FAULT_UNSUP &&
          a32_irq.fault_class == ERR_UNSUPPORTED_EXEC &&
          !a32_irq.has_esr && !a32_irq.has_far);

    struct exc_slot_policy a32_serr = exc_slot_policy_get(EXC_SLOT_LOWER_A32_SERROR, true);
    CHECK(a32_serr.owner == EXC_OWNER_GUEST &&
          a32_serr.disp == EXC_DISP_GUEST_FAULT_UNSUP &&
          a32_serr.fault_class == ERR_UNSUPPORTED_EXEC &&
          a32_serr.has_esr && !a32_serr.has_far);

    /* Out-of-range slots fall back to EL2 fatal without ESR/FAR reads. */
    struct exc_slot_policy oob1 = exc_slot_policy_get(EXC_SLOT_COUNT, true);
    struct exc_slot_policy oob2 = exc_slot_policy_get(~0U, true);
    CHECK(oob1.owner == EXC_OWNER_EL2 && oob1.disp == EXC_DISP_EL2_FATAL &&
          !oob1.has_esr && !oob1.has_far);
    CHECK(oob2.owner == EXC_OWNER_EL2 && oob2.disp == EXC_DISP_EL2_FATAL &&
          !oob2.has_esr && !oob2.has_far);
}

void vgic_ctx(void)
{
    u64 q[VGIC_PEND_Q_CAP];
    u16 head = 0, tail = 0, count = 0, peak = 0;
    u64 enq = 0, drop = 0;
    struct vgic_pend_refs pq = { q, &head, &tail, &count, &peak, &enq, &drop };
    u64 lrs[4] = { 0, 0, 0, 0 };

    /* ICH_VTR_EL2.ListRegs decoding and clamping to VGIC_MAX_LRS. */
    CHECK(vgic_vtr_nr_lrs(0UL) == 1u);
    CHECK(vgic_vtr_nr_lrs(3UL) == 4u);
    CHECK(vgic_vtr_nr_lrs(15UL) == 16u);
    CHECK(vgic_vtr_nr_lrs(31UL) == 16u);

    /* ICH_VTR_EL2.PREbits/PRIbits -> AP0R/AP1R register group count (IHI 0069). */
    u64 vtr_pre5 = (4UL << ICH_VTR_PRIBITS_SHIFT) | (4UL << ICH_VTR_PREBITS_SHIFT) | 3UL;
    u64 vtr_pre6 = (5UL << ICH_VTR_PRIBITS_SHIFT) | (5UL << ICH_VTR_PREBITS_SHIFT) | 3UL;
    u64 vtr_pre7 = (6UL << ICH_VTR_PRIBITS_SHIFT) | (6UL << ICH_VTR_PREBITS_SHIFT) | 7UL;
    u64 vtr_low  = (3UL << ICH_VTR_PRIBITS_SHIFT) | (3UL << ICH_VTR_PREBITS_SHIFT) | 3UL;

    CHECK(vgic_vtr_pri_bits(vtr_pre5) == 5u && vgic_vtr_pre_bits(vtr_pre5) == 5u &&
          vgic_vtr_nr_aprs(vtr_pre5) == 1u);
    CHECK(vgic_vtr_pri_bits(vtr_pre6) == 6u && vgic_vtr_pre_bits(vtr_pre6) == 6u &&
          vgic_vtr_nr_aprs(vtr_pre6) == 2u);
    CHECK(vgic_vtr_pri_bits(vtr_pre7) == 7u && vgic_vtr_pre_bits(vtr_pre7) == 7u &&
          vgic_vtr_nr_aprs(vtr_pre7) == 4u);
    CHECK(vgic_vtr_nr_aprs(vtr_low) == 1u);

    /* ICH_HCR_EL2 EOIcount extraction and MI disarm behavior. */
    u64 hcr_eoi = ICH_HCR_EN | ICH_HCR_NPIE | ICH_HCR_UIE |
                  ICH_HCR_LRENPIE | (5UL << ICH_HCR_EOICOUNT_SHIFT);
    CHECK(vgic_hcr_eoi_count(0UL) == 0u);
    CHECK(vgic_hcr_eoi_count(1UL << ICH_HCR_EOICOUNT_SHIFT) == 1u);
    CHECK(vgic_hcr_eoi_count(31UL << ICH_HCR_EOICOUNT_SHIFT) == 31u);
    CHECK(vgic_hcr_disarm_mi(hcr_eoi, true) ==
          (ICH_HCR_EN | (5UL << ICH_HCR_EOICOUNT_SHIFT)));
    CHECK(vgic_hcr_disarm_mi(hcr_eoi, false) == VGIC_HCR_HOST_IDLE);

    /* Overflow queue dedup, peak tracking, and exact drop accounting. */
    for (u32 i = 0; i < 72u; i++) {
        u64 lr = (u64)(40u + i) | (0x40UL << ICH_LR_PRIO_SHIFT) |
                 ICH_LR_GROUP1 | ICH_LR_PENDING;
        vgic_pend_push(&pq, lr, true);
    }
    CHECK(count == VGIC_PEND_Q_CAP && enq == VGIC_PEND_Q_CAP &&
          peak == VGIC_PEND_Q_CAP && drop == 8u);
    /* Pushing a duplicate already in pend_q must neither enqueue nor drop. */
    vgic_pend_push(&pq, 40UL | (0x40UL << ICH_LR_PRIO_SHIFT) |
                   ICH_LR_GROUP1 | ICH_LR_PENDING, true);
    CHECK(count == VGIC_PEND_Q_CAP && enq == VGIC_PEND_Q_CAP && drop == 8u);

    /* Reset queue and test equal-priority FIFO drain. */
    head = tail = count = peak = 0;
    enq = drop = 0;
    for (u32 i = 0; i < 6u; i++) {
        u64 lr = (u64)(50u + i) | (0x40UL << ICH_LR_PRIO_SHIFT) |
                 ICH_LR_GROUP1 | ICH_LR_PENDING;
        if (vgic_hw_try_load(lrs, 4u, lr) != 1)
            vgic_pend_push(&pq, lr, true);
    }
    CHECK(enq == 2u && peak == 2u && count == 2u);
    CHECK(vgic_lr_vintid(lrs[0]) == 50u && vgic_lr_vintid(lrs[3]) == 53u);
    lrs[0] = 0UL;
    vgic_drain_lrs(&pq, lrs, 4u);
    CHECK(vgic_lr_vintid(lrs[0]) == 54u && count == 1u);

    /* Priority-aware eviction replaces lowest-urgency Pending-only LR. */
    head = tail = count = peak = 0;
    enq = drop = 0;
    lrs[0] = 50UL | (0xA0UL << ICH_LR_PRIO_SHIFT) | ICH_LR_GROUP1 | ICH_LR_PENDING;
    lrs[1] = 51UL | (0x80UL << ICH_LR_PRIO_SHIFT) | ICH_LR_GROUP1 | ICH_LR_PENDING;
    lrs[2] = 52UL | (0x60UL << ICH_LR_PRIO_SHIFT) | ICH_LR_GROUP1 | ICH_LR_PENDING;
    lrs[3] = 53UL | (0x40UL << ICH_LR_PRIO_SHIFT) | ICH_LR_GROUP1 | ICH_LR_PENDING;
    vgic_pend_push(&pq, 54UL | (0x20UL << ICH_LR_PRIO_SHIFT) | ICH_LR_GROUP1 | ICH_LR_PENDING, true);
    vgic_pend_push(&pq, 55UL | (0x10UL << ICH_LR_PRIO_SHIFT) | ICH_LR_GROUP1 | ICH_LR_PENDING, true);
    vgic_drain_lrs(&pq, lrs, 4u);
    CHECK(count == 2u && drop == 0u);
    CHECK(vgic_lr_vintid(lrs[0]) == 55u && vgic_lr_prio(lrs[0]) == 0x10u);
    CHECK(vgic_lr_vintid(lrs[1]) == 54u && vgic_lr_prio(lrs[1]) == 0x20u);
    CHECK(vgic_lr_vintid(lrs[2]) == 52u && vgic_lr_vintid(lrs[3]) == 53u);
    CHECK(vgic_pend_contains(&pq, 50u) && vgic_pend_contains(&pq, 51u));

    /* Evicting a Pending-only LR preserves FIFO order against equal-priority queued entries. */
    head = tail = count = peak = 0;
    enq = drop = 0;
    lrs[0] = 50UL | (0x40UL << ICH_LR_PRIO_SHIFT) | ICH_LR_GROUP1 | ICH_LR_PENDING;
    lrs[1] = 51UL | (0x20UL << ICH_LR_PRIO_SHIFT) | ICH_LR_GROUP1 | ICH_LR_PENDING;
    lrs[2] = 52UL | (0x20UL << ICH_LR_PRIO_SHIFT) | ICH_LR_GROUP1 | ICH_LR_PENDING;
    lrs[3] = 53UL | (0x20UL << ICH_LR_PRIO_SHIFT) | ICH_LR_GROUP1 | ICH_LR_PENDING;
    vgic_pend_push(&pq, 54UL | (0x40UL << ICH_LR_PRIO_SHIFT) | ICH_LR_GROUP1 | ICH_LR_PENDING, true);
    vgic_pend_push(&pq, 55UL | (0x10UL << ICH_LR_PRIO_SHIFT) | ICH_LR_GROUP1 | ICH_LR_PENDING, true);
    vgic_drain_lrs(&pq, lrs, 4u);
    CHECK(count == 2u && drop == 0u);
    CHECK(vgic_lr_vintid(lrs[0]) == 55u && vgic_lr_prio(lrs[0]) == 0x10u);
    CHECK(vgic_lr_vintid(pq.q[head]) == 50u);
    CHECK(vgic_lr_vintid(pq.q[(head + 1u) & VGIC_PEND_Q_MASK]) == 54u);
    lrs[0] = 0UL;
    vgic_drain_lrs(&pq, lrs, 4u);
    CHECK(vgic_lr_vintid(lrs[0]) == 50u && count == 1u);
    lrs[0] = 0UL;
    vgic_drain_lrs(&pq, lrs, 4u);
    CHECK(vgic_lr_vintid(lrs[0]) == 54u && count == 0u);

    /* Active (0b10) and Pending+Active (0b11) LRs must never be evicted. */
    head = tail = count = peak = 0;
    enq = drop = 0;
    lrs[0] = 60UL | (0xE0UL << ICH_LR_PRIO_SHIFT) | ICH_LR_GROUP1 | ICH_LR_ACTIVE;
    lrs[1] = 61UL | (0xD0UL << ICH_LR_PRIO_SHIFT) | ICH_LR_GROUP1 | ICH_LR_ACTIVE | ICH_LR_PENDING;
    lrs[2] = 62UL | (0xC0UL << ICH_LR_PRIO_SHIFT) | ICH_LR_GROUP1 | ICH_LR_ACTIVE;
    lrs[3] = 63UL | (0xB0UL << ICH_LR_PRIO_SHIFT) | ICH_LR_GROUP1 | ICH_LR_ACTIVE;
    vgic_pend_push(&pq, 64UL | (0x10UL << ICH_LR_PRIO_SHIFT) | ICH_LR_GROUP1 | ICH_LR_PENDING, true);
    vgic_drain_lrs(&pq, lrs, 4u);
    CHECK(count == 1u && vgic_lr_vintid(lrs[0]) == 60u && vgic_lr_vintid(lrs[1]) == 61u);

    /* Active HW LR stays queued (never merged); Active non-HW LR merges. */
    head = tail = count = peak = 0;
    enq = drop = 0;
    lrs[0] = 27UL | (27UL << 32) | (0x20UL << ICH_LR_PRIO_SHIFT) |
             ICH_LR_GROUP1 | ICH_LR_HW | ICH_LR_ACTIVE;
    lrs[1] = 70UL | (0x40UL << ICH_LR_PRIO_SHIFT) | ICH_LR_GROUP1 | ICH_LR_ACTIVE;
    lrs[2] = 71UL | (0x40UL << ICH_LR_PRIO_SHIFT) | ICH_LR_GROUP1 | ICH_LR_ACTIVE;
    lrs[3] = 72UL | (0x40UL << ICH_LR_PRIO_SHIFT) | ICH_LR_GROUP1 | ICH_LR_ACTIVE;
    vgic_pend_push(&pq, 27UL | (27UL << 32) | (0x20UL << ICH_LR_PRIO_SHIFT) |
                   ICH_LR_GROUP1 | ICH_LR_HW | ICH_LR_PENDING, true);
    vgic_pend_push(&pq, 70UL | (0x40UL << ICH_LR_PRIO_SHIFT) |
                   ICH_LR_GROUP1 | ICH_LR_PENDING, true);
    vgic_drain_lrs(&pq, lrs, 4u);
    CHECK(count == 1u && vgic_pend_contains(&pq, 27u));
    CHECK(vgic_lr_state(lrs[0]) == 2u);
    CHECK(vgic_lr_state(lrs[1]) == 3u);

    /* vgic_compute_hcr MI gating avoids storms. */
    CHECK(vgic_compute_hcr(lrs, 4u, 0u) == ICH_HCR_EN);
    CHECK(vgic_compute_hcr(lrs, 4u, 1u) == (ICH_HCR_EN | ICH_HCR_NPIE));
    lrs[1] = 70UL | (0x40UL << ICH_LR_PRIO_SHIFT) | ICH_LR_GROUP1 | ICH_LR_ACTIVE;
    CHECK(vgic_compute_hcr(lrs, 4u, 1u) == (ICH_HCR_EN | ICH_HCR_UIE));
    lrs[0] = lrs[1] = lrs[2] = 0UL;
    CHECK(vgic_compute_hcr(lrs, 4u, 1u) == ICH_HCR_EN);
}
