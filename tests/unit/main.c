/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
/*
 * Host unit test driver. Note: this test binary links GPL-2.0-only kernel
 * inline helpers (stage2_range.h, frt_acct.h, rt_hrtimer_heap.h, rt_cpio.h)
 * and dual-licensed common/eshine_log_core.c.
 */
#include "utest.h"
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "kernel/include/types.h"
#include "arch/arm64/include/mm.h"

u32 s2_test_hw_parange = 2U; /* 40-bit PA (Cortex-A57 default) */
u64 s2_test_reserved_page = 0x409ff000ULL;
u32 s2_test_tlbi_count;
u64 s2_test_last_tlbi_ipa;
u64 s2_test_last_tlbi_vtcr;

#include "common/eshine_log.h"
#include "hypervisor/arch/arm64/mm/stage2_range.h"
#include "hypervisor/drivers/include/vgic_ctx.h"
#include "hypervisor/drivers/include/virtio_latency.h"
#include "hypervisor/kernel/include/exc_policy.h"
#include "hypervisor/kernel/include/frt_acct.h"
#include "hypervisor/kernel/include/psci.h"
#include "hypervisor/kernel/include/resource_policy.h"
#include "rtos/include/rt_cpio.h"
#include "rtos/include/rt_hrtimer_heap.h"

#define main rfc8439_block
#include "tools/verify/chacha20_test.c"
#undef main

#define ES_RING_SIZE (32 * 1024)

static unsigned long long host_clock_us;
static unsigned int host_emit_count;
unsigned long long log_clock_us(void) { return host_clock_us; }
void log_emit_str(const char *s, unsigned int len)
{
    (void)s;
    (void)len;
    host_emit_count++;
}

static void log_filter(void)
{
    eshine_log_module_t __eshine_log_mod = { .name = "utest", .level = ES_LOG_INF };
    unsigned int side_effect = 0;

    host_emit_count = 0;
    log_set_global_level(ES_LOG_INF);
    ES_LOG_EMIT(ES_LOG_DBG, "skip %u", ++side_effect);
    CHECK(side_effect == 0 && host_emit_count == 0);

    log_set_global_level(ES_LOG_DBG);
    ES_LOG_EMIT(ES_LOG_DBG, "boost %u", ++side_effect);
    CHECK(side_effect == 1 && host_emit_count == 1);

    __eshine_log_mod.level = ES_LOG_NONE;
    ES_LOG_EMIT(ES_LOG_ERR, "muted %u", ++side_effect);
    CHECK(side_effect == 1 && host_emit_count == 1);
    eshine_log_emit(&__eshine_log_mod, ES_LOG_ERR, __FILE__, __LINE__, __func__, "muted");
    CHECK(host_emit_count == 1);

    log_set_global_level(ES_LOG_INF);
}

static void log_ring(void)
{
    char data[ES_RING_SIZE + 2], out[ES_RING_SIZE];
    unsigned cursor = 0;

    memset(data, 'a', sizeof data);
    memcpy(data + ES_RING_SIZE, "bc", 2);
    eshine_log_ring_raw(data, sizeof data);
    CHECK(eshine_log_ring_delta(out, sizeof out - 2, &cursor) == sizeof out - 2);
    CHECK(cursor == ES_RING_SIZE && !memcmp(out, data + 2, sizeof out - 2));
    CHECK(eshine_log_ring_delta(out, sizeof out, &cursor) == 2);
    CHECK(!memcmp(out, "bc", 2));
    CHECK(!eshine_log_ring_delta(out, 1, &cursor));
}

static int fmt_check(char *buf, unsigned int sz, const char *fmt, ...)
{
    va_list ap;
    int n;

    va_start(ap, fmt);
    n = log_vsnprintf(buf, sz, fmt, ap);
    va_end(ap);
    return n;
}

static void log_format(void)
{
    char buf[128];

    fmt_check(buf, sizeof buf, "%d %d %lld %u %x %zx %s %c",
              INT_MIN, 42, (long long)LLONG_MIN, 7u, 0xabu,
              (size_t)0x1234, "ok", '!');
    CHECK(!strcmp(buf, "-2147483648 42 -9223372036854775808 7 ab 1234 ok !"));
    fmt_check(buf, 5, "abcdef");
    CHECK(!strcmp(buf, "abcd"));
    CHECK(fmt_check(buf, 1, "abc") == 0 && buf[0] == '\0');
}

static void log_ratelimit(void)
{
    eshine_log_ratelimit_t rl = {0};

    host_clock_us = 0;
    CHECK(eshine_log_ratelimit(&rl, 1000, 2) == 1);
    CHECK(eshine_log_ratelimit(&rl, 1000, 2) == 1);
    CHECK(eshine_log_ratelimit(&rl, 1000, 2) == 0);
    CHECK(rl.suppressed == 1);
    host_clock_us = 999;
    CHECK(eshine_log_ratelimit(&rl, 1000, 2) == 0);
    host_clock_us = 1000;
    CHECK(eshine_log_ratelimit(&rl, 1000, 2) == 1);
}

static void stage2(void)
{
    struct vm_space sp = {0}, tmp = {0};
    struct stage2_pool_info pool;
    const u64 G = 0x40000000ULL;
    const u64 M2 = 0x200000ULL;
    const u64 P4 = 0x1000ULL;

    /* Range helper boundary checks. */
    CHECK(stage2_guest_range(0x7000, 4096, 0x8000UL));
    CHECK(!stage2_guest_range(0x7000, 4097, 0x8000UL));
    CHECK(!stage2_guest_range(0x8fff, 1, 0x8000UL));
    CHECK(stage2_guest_range(0x9000, 1, 0x8000UL));
    CHECK(stage2_guest_range((1ULL << 48) - 1, 1, 0x8000UL));
    CHECK(!stage2_guest_range((1ULL << 48) - 1, 2, 0x8000UL));
    CHECK(!stage2_guest_range(1, UINT64_MAX, 0x8000UL));

    s2_test_hw_parange = 2U; /* 40-bit PA */
    s2_test_reserved_page = 0x409ff000ULL;
    s2_test_tlbi_count = 0U;

    /* Multi-region RAM (1 GiB L1 block + 2 MiB L2 blocks + high PA) & devices. */
    struct mem_region mem_multi[3] = {
        { .ipa = 0x40000000ULL, .pa = 0x50000000ULL, .size = 16 * 0x100000ULL, .attr = S2_ATTR_NORMAL },
        { .ipa = 0x80000000ULL, .pa = 0x100000000ULL, .size = G, .attr = S2_ATTR_NORMAL },
        { .ipa = 0x100000000ULL, .pa = 0x140000000ULL, .size = 4 * M2, .attr = S2_ATTR_NORMAL },
    };
    struct vm_device dev_multi[3] = {
        { .ipa = 0x09000000ULL, .pa = 0x00000000ULL, .size = P4, .attr = S2_ATTR_EMULATED, .dev = 1 },
        { .ipa = 0x0c000000ULL, .pa = 0x0c000000ULL, .size = 2 * P4, .attr = S2_ATTR_DEVICE, .dev = 2 },
        { .ipa = 0x0e000000ULL, .pa = 0x180000000ULL, .size = P4, .attr = S2_ATTR_DEVICE, .dev = 3 },
    };
    CHECK(stage2_build_ipa(&sp, 1, 32, mem_multi, 3, dev_multi, 3) == 0);
    CHECK(sp.ipa_bits == 33U); /* max_ipa_end = 0x100800000 -> needs 33 bits */
    CHECK((sp.vtcr & 0x3FUL) == (64U - 33U));
    CHECK(((sp.vtcr >> 16) & 7UL) == 2UL);
    /* L2 block in slot 1 */
    u64 ram_l2_desc = stage2_walk(&sp, 0x40000000ULL);
    CHECK((ram_l2_desc & 0x3UL) == 0x1UL);
    CHECK((ram_l2_desc & 0x0000FFFFFFFFF000ULL) == 0x50000000ULL);
    CHECK((ram_l2_desc & S2_DESC_XN_MASK) == S2_DESC_XN_NONE);
    /* 1 GiB L1 block at 0x80000000 -> high PA 0x100000000 */
    u64 ram_l1_desc = stage2_walk(&sp, 0x80000000ULL);
    CHECK((sp.pgd[2] & 0x3UL) == 0x1UL);
    CHECK((ram_l1_desc & 0x0000FFFFFFFFF000ULL) == 0x100000000ULL);
    CHECK((ram_l1_desc & S2_DESC_XN_MASK) == S2_DESC_XN_NONE);
    /* Extended IPA 0x100000000 -> PA 0x140000000 */
    u64 ram_ext_desc = stage2_walk(&sp, 0x100000000ULL);
    CHECK((ram_ext_desc & 0x0000FFFFFFFFF000ULL) == 0x140000000ULL);
    CHECK((ram_ext_desc & S2_DESC_XN_MASK) == S2_DESC_XN_NONE);
    /* Emulated device hole stays unmapped */
    CHECK(stage2_walk(&sp, 0x09000000ULL) == 0ULL);
    /* Passthrough multi-page devices across separate L2/L3 tables */
    u64 dev0_desc = stage2_walk(&sp, 0x0c000000ULL);
    u64 dev1_desc = stage2_walk(&sp, 0x0c001000ULL);
    u64 dev2_desc = stage2_walk(&sp, 0x0e000000ULL);
    CHECK((dev0_desc & 0x3UL) == 0x3UL);
    CHECK((dev0_desc & S2_DESC_XN_MASK) == S2_DESC_XN_ALL);
    CHECK(((dev0_desc >> 2) & 0xFUL) == S2_ATTR_DEVICE);
    CHECK(((dev0_desc >> 8) & 0x3UL) == 0UL);
    CHECK((dev1_desc & 0x0000FFFFFFFFF000ULL) == 0x0c001000ULL);
    CHECK((dev1_desc & S2_DESC_XN_MASK) == S2_DESC_XN_ALL);
    CHECK(((dev1_desc >> 2) & 0xFUL) == S2_ATTR_DEVICE);
    CHECK(((dev1_desc >> 8) & 0x3UL) == 0UL);
    CHECK((dev2_desc & 0x0000FFFFFFFFF000ULL) == 0x180000000ULL);
    CHECK((dev2_desc & S2_DESC_XN_MASK) == S2_DESC_XN_ALL);
    CHECK(((dev2_desc >> 2) & 0xFUL) == S2_ATTR_DEVICE);
    CHECK(((dev2_desc >> 8) & 0x3UL) == 0UL);

    /* stage2_window_toggle in empty L1 slot allocates L2 on demand. */
    struct mem_region win = { .ipa = 0x140000000ULL, .pa = 0x102000000ULL, .size = M2, .attr = S2_ATTR_NORMAL };
    u32 tables_before = sp.nr_tables;
    CHECK(stage2_window_toggle(&sp, &win, 0) == -1);
    CHECK(stage2_window_toggle(&sp, &win, 1) == 0);
    CHECK(sp.nr_tables == tables_before + 1U);
    CHECK(s2_test_tlbi_count == 1U && s2_test_last_tlbi_ipa == win.ipa);
    CHECK(s2_test_last_tlbi_vtcr == sp.vtcr);
    u64 win_desc = stage2_walk(&sp, win.ipa);
    CHECK((win_desc & 0x0000FFFFFFFFF000ULL) == win.pa);
    CHECK((win_desc & S2_DESC_XN_MASK) == S2_DESC_XN_NONE);
    CHECK(stage2_window_toggle(&sp, &win, 1) == -1); /* double on */
    CHECK(stage2_window_toggle(&sp, &win, 0) == 0);
    CHECK(stage2_window_toggle(&sp, &win, 0) == -1); /* double off */
    CHECK(stage2_walk(&sp, win.ipa) == 0ULL);

    /* Reject window toggle inside a 1 GiB L1 block. */
    struct mem_region in_l1 = { .ipa = 0x80000000ULL, .pa = 0x100000000ULL, .size = M2, .attr = S2_ATTR_NORMAL };
    CHECK(stage2_window_toggle(&sp, &in_l1, 0) == -1);

    /* 39-bit extended IPA (requires PARange >= 40-bit). */
    struct mem_region mem_39 = { .ipa = 0x4000000000ULL, .pa = 0x50000000ULL, .size = M2, .attr = S2_ATTR_NORMAL };
    CHECK(stage2_build_ipa(&tmp, 2, 32, &mem_39, 1, NULL, 0) == 0);
    CHECK(tmp.ipa_bits == 39U && (tmp.vtcr & 0x3FUL) == 25U);
    CHECK((stage2_walk(&tmp, 0x4000000000ULL) & 0x0000FFFFFFFFF000ULL) == 0x50000000ULL);
    stage2_destroy(&tmp);

    /* PARange clamping/rejection across 32/36/40/42/44/48-bit. */
    struct mem_region mem_hi_pa = { .ipa = 0x40000000ULL, .pa = 0x100000000ULL, .size = M2, .attr = S2_ATTR_NORMAL };
    s2_test_hw_parange = 0U; /* 32-bit PA */
    CHECK(stage2_build_ipa(&tmp, 0, 32, &mem_hi_pa, 1, NULL, 0) == -1);
    CHECK(stage2_build_ipa(&tmp, 0, 36, mem_multi, 1, NULL, 0) == -1);
    const u32 paranges[] = { 1U, 2U, 3U, 4U, 5U };
    for (u32 i = 0; i < 5U; i++) {
        s2_test_hw_parange = paranges[i];
        CHECK(stage2_build_ipa(&tmp, 0, 32, &mem_hi_pa, 1, NULL, 0) == 0);
        CHECK(((tmp.vtcr >> 16) & 7UL) == paranges[i]);
        stage2_destroy(&tmp);
    }
    s2_test_hw_parange = 2U;

    /* Invalid layouts: overlaps, misalignment, zero size, overflow, reboot page, vmid. */
    struct mem_region ov_mem[2] = {
        { .ipa = 0x40000000ULL, .pa = 0x50000000ULL, .size = 2 * M2, .attr = S2_ATTR_NORMAL },
        { .ipa = 0x40200000ULL, .pa = 0x51000000ULL, .size = M2, .attr = S2_ATTR_NORMAL },
    };
    CHECK(stage2_build_ipa(&tmp, 0, 32, ov_mem, 2, NULL, 0) == -1);
    struct vm_device ov_dev[1] = {
        { .ipa = 0x40000000ULL, .pa = 0x09000000ULL, .size = P4, .attr = S2_ATTR_DEVICE, .dev = 1 },
    };
    CHECK(stage2_build_ipa(&tmp, 0, 32, ov_mem, 1, ov_dev, 1) == -1);
    struct vm_device ov_dev2[2] = {
        { .ipa = 0x09000000ULL, .pa = 0x09000000ULL, .size = 2 * P4, .attr = S2_ATTR_DEVICE, .dev = 1 },
        { .ipa = 0x09001000ULL, .pa = 0x09001000ULL, .size = P4, .attr = S2_ATTR_EMULATED, .dev = 2 },
    };
    CHECK(stage2_build_ipa(&tmp, 0, 32, NULL, 0, ov_dev2, 2) == -1);
    struct mem_region bad_pa = { .ipa = 0x40000000ULL, .pa = 0x40800000ULL, .size = M2, .attr = S2_ATTR_NORMAL };
    CHECK(stage2_build_ipa(&tmp, 0, 32, &bad_pa, 1, NULL, 0) == -1); /* hits __reboot_page */
    struct mem_region bad_align = { .ipa = 0x40001000ULL, .pa = 0x50000000ULL, .size = M2, .attr = S2_ATTR_NORMAL };
    CHECK(stage2_build_ipa(&tmp, 0, 32, &bad_align, 1, NULL, 0) == -1);
    struct mem_region bad_zero = { .ipa = 0x40000000ULL, .pa = 0x50000000ULL, .size = 0, .attr = S2_ATTR_NORMAL };
    CHECK(stage2_build_ipa(&tmp, 0, 32, &bad_zero, 1, NULL, 0) == -1);
    struct mem_region bad_ovf = { .ipa = ~0ULL - M2 + 1, .pa = 0x50000000ULL, .size = 2 * M2, .attr = S2_ATTR_NORMAL };
    CHECK(stage2_build_ipa(&tmp, 0, 32, &bad_ovf, 1, NULL, 0) == -1);
    CHECK(stage2_build_ipa(&tmp, 255, 32, mem_multi, 1, NULL, 0) == -1);

    /* Pool exhaustion & transactional rollback leave existing `sp` intact. */
    struct vm_device many_devs[32];
    for (u32 i = 0; i < 32U; i++) {
        many_devs[i] = (struct vm_device){
            .ipa = G + (u64)i * G + M2,
            .pa = 0x50000000ULL + (u64)i * P4,
            .size = P4,
            .attr = S2_ATTR_DEVICE,
            .dev = i,
        };
    }
    stage2_pool_stats(&pool);
    u32 used_before = pool.used;
    u64 orig_vttbr = sp.vttbr;
    CHECK(stage2_build_ipa(&sp, 1, 32, NULL, 0, many_devs, 32U) == -1);
    stage2_pool_stats(&pool);
    CHECK(pool.used == used_before);
    CHECK(sp.vttbr == orig_vttbr);
    CHECK((stage2_walk(&sp, 0x80000000ULL) & 0x0000FFFFFFFFF000ULL) == 0x100000000ULL);

    /* Destroy & cycle checks confirm zero leaks and bounded peak. */
    stage2_destroy(&sp);
    stage2_pool_stats(&pool);
    CHECK(pool.used == 0U && pool.peak <= pool.total);
    for (u32 i = 0; i < 40U; i++) {
        CHECK(stage2_build_ipa(&tmp, i % 3U, 32, mem_multi, 3, dev_multi, 3) == 0);
        CHECK((stage2_walk(&tmp, 0x40000000ULL) & S2_DESC_XN_MASK) == S2_DESC_XN_NONE);
        CHECK(stage2_walk(&tmp, 0x09000000ULL) == 0ULL);
        CHECK((stage2_walk(&tmp, 0x0c000000ULL) & S2_DESC_XN_MASK) == S2_DESC_XN_ALL);
        stage2_destroy(&tmp);
    }
    stage2_pool_stats(&pool);
    CHECK(pool.used == 0U && pool.total == S2_POOL_PAGES);
}

static void exc_policy(void)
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

static void vgic_ctx(void)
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

static void frt(void)
{
    struct vm_frt f = {0};

    f.budget_cycles = 200;
    f.budget_ticks = 2;
    CHECK(!frt_charge_locked(&f, 0, 100, 100, 1000, true));
    CHECK(frt_charge_locked(&f, 100, 200, 100, 1000, true));
    CHECK(frt_charge_locked(&f, 200, 950, 100, 1000, false) && f.throttled == 1);
    CHECK(!frt_charge_locked(&f, 950, 1020, 100, 1000, false));
    CHECK(f.last_used_cycles == 1000 && f.used_cycles == 20);
    CHECK(!f.throttled_frame);

    struct vm_frt dedicated = {0};
    CHECK(!frt_charge_locked(&dedicated, 0, 900, 100, 1000, true));
    CHECK(dedicated.used_cycles == 900 && !dedicated.throttled);
    CHECK(f.used_cycles == 20);
}

static void hrtimer(void)
{
    struct rt_hrtimer_cpu cpu = {0};
    struct rt_hrtimer t[RT_HRTIMER_MAX] = {0}, extra = {0};
    for (unsigned i = 0; i < RT_HRTIMER_MAX; i++) {
        t[i].deadline_cycles = RT_HRTIMER_MAX - i;
        CHECK(!heap_push_locked(&cpu, &t[i]));
    }
    CHECK(heap_push_locked(&cpu, &extra) == -1);
    heap_remove_locked(&cpu, &t[5]);
    CHECK(t[5].heap_idx == RT_HRTIMER_NONE);
    t[0].deadline_cycles = 0;
    heap_rebuild_locked(&cpu);
    CHECK(heap_pop_locked(&cpu) == t);
    for (unsigned i = RT_HRTIMER_MAX - 1; i; i--)
        if (i != 5)
            CHECK(heap_pop_locked(&cpu) == &t[i]);
    CHECK(cpu.count == 0);
}

static void chacha(void)
{
    uint32_t x[16] = {0x11111111, 0x01020304, 0x9b8d6f43, 0x01234567};
    chacha_qr(x, 0, 1, 2, 3);
    CHECK(x[0] == 0xea2a92f4 && x[1] == 0xcb1cf8ce);
    CHECK(x[2] == 0x4581472e && x[3] == 0x5881c4bb);
    CHECK(!rfc8439_block());
}

static void cpio(void)
{
    CHECK(rf_hex8("00aB12Ef") == 0xab12ef);
    CHECK(rf_hex8("FFFFFFFF") == UINT32_MAX);
    CHECK(!rf_hex8("1234567g"));
}

static void psci_lifecycle(void)
{
    const u64 ram_ipa = 0x40000000UL;
    const u64 ram_sz  = 0x02000000UL;
    const u64 entry   = 0x40001000UL;
    u32 vi = 99U;
    u32 st = VCPU_POWER_OFF;

    /* MPIDR decoding: Aff0 + optional U/RES1 bit 31 only. */
    CHECK(psci_mpidr_to_vcpu(0x0UL, 2U, &vi) && vi == 0U);
    CHECK(psci_mpidr_to_vcpu(0x1UL, 2U, &vi) && vi == 1U);
    CHECK(psci_mpidr_to_vcpu(0x80000000UL, 2U, &vi) && vi == 0U);
    CHECK(psci_mpidr_to_vcpu(0x80000001UL, 2U, &vi) && vi == 1U);
    CHECK(!psci_mpidr_to_vcpu(0x2UL, 2U, &vi));
    CHECK(!psci_mpidr_to_vcpu(0x8000000fUL, 2U, &vi));
    CHECK(!psci_mpidr_to_vcpu(0x100UL, 2U, &vi));
    CHECK(!psci_mpidr_to_vcpu(0x40000000UL, 2U, &vi));
    CHECK(!psci_mpidr_to_vcpu(0x100000000UL, 2U, &vi));

    /* Entry address bounds and 4-byte alignment checks. */
    CHECK(psci_entry_valid(ram_ipa, ram_ipa, ram_sz));
    CHECK(psci_entry_valid(ram_ipa + ram_sz - 4UL, ram_ipa, ram_sz));
    CHECK(!psci_entry_valid(0UL, ram_ipa, ram_sz));
    CHECK(!psci_entry_valid(entry + 1UL, ram_ipa, ram_sz));
    CHECK(!psci_entry_valid(entry + 2UL, ram_ipa, ram_sz));
    CHECK(!psci_entry_valid(entry + 3UL, ram_ipa, ram_sz));
    CHECK(!psci_entry_valid(ram_ipa - 4UL, ram_ipa, ram_sz));
    CHECK(!psci_entry_valid(ram_ipa + ram_sz, ram_ipa, ram_sz));
    CHECK(!psci_entry_valid(ram_ipa + ram_sz - 2UL, ram_ipa, ram_sz));
    CHECK(!psci_entry_valid(~0UL - 3UL, ram_ipa, ram_sz));

    /* Full OFF -> ON_PENDING -> ON -> OFF -> re-ON cycle. */
    CHECK(psci_power_to_aff(st) == PSCI_AFF_OFF);
    CHECK(!psci_vcpu_can_wake_wfi(st));
    CHECK(!psci_cpu_off_allowed(1U, st));
    CHECK(psci_cpu_on_begin(&st, true, false, 0UL, ram_ipa, ram_sz) == PSCI_RET_INVALID_ADDRESS);
    CHECK(st == VCPU_POWER_OFF);
    CHECK(psci_cpu_on_begin(&st, false, false, entry, ram_ipa, ram_sz) == PSCI_RET_DENIED);
    CHECK(st == VCPU_POWER_OFF);
    CHECK(psci_cpu_on_begin(&st, true, true, entry, ram_ipa, ram_sz) == PSCI_RET_DENIED);
    CHECK(st == VCPU_POWER_OFF);

    CHECK(psci_cpu_on_begin(&st, true, false, entry, ram_ipa, ram_sz) == PSCI_RET_SUCCESS);
    CHECK(st == VCPU_POWER_ON_PENDING);
    CHECK(psci_power_to_aff(st) == PSCI_AFF_ON_PENDING);
    CHECK(!psci_vcpu_can_wake_wfi(st));
    CHECK(psci_cpu_on_begin(&st, true, false, entry, ram_ipa, ram_sz) == PSCI_RET_ON_PENDING);
    CHECK(!psci_cpu_off_allowed(1U, st));

    CHECK(psci_cpu_on_publish(&st));
    CHECK(st == VCPU_POWER_ON);
    CHECK(!psci_cpu_on_publish(&st));
    CHECK(psci_power_to_aff(st) == PSCI_AFF_ON);
    CHECK(psci_vcpu_can_wake_wfi(st));
    CHECK(psci_cpu_on_begin(&st, true, true, entry, ram_ipa, ram_sz) == PSCI_RET_ALREADY_ON);
    CHECK(!psci_cpu_off_allowed(0U, st));
    CHECK(psci_cpu_off_allowed(1U, st));

    psci_cpu_off_publish(&st);
    CHECK(st == VCPU_POWER_OFF);
    CHECK(psci_cpu_on_begin(&st, true, false, entry, ram_ipa, ram_sz) == PSCI_RET_SUCCESS);
    CHECK(st == VCPU_POWER_ON_PENDING);

    /* PSCI_FEATURES matrix. */
    CHECK(psci_is_supported_fn(PSCI_FN_VERSION));
    CHECK(psci_is_supported_fn(PSCI_FN_CPU_ON_32));
    CHECK(psci_is_supported_fn(PSCI_FN_CPU_ON_64));
    CHECK(psci_is_supported_fn(PSCI_FN_CPU_OFF));
    CHECK(psci_is_supported_fn(PSCI_FN_AFFINITY_INFO_32));
    CHECK(psci_is_supported_fn(PSCI_FN_AFFINITY_INFO_64));
    CHECK(psci_is_supported_fn(PSCI_FN_SYSTEM_OFF));
    CHECK(psci_is_supported_fn(PSCI_FN_SYSTEM_RESET));
    CHECK(psci_is_supported_fn(PSCI_FN_FEATURES));
    CHECK(psci_is_supported_fn(PSCI_FN_CPU_SUSPEND_32));
    CHECK(psci_is_supported_fn(PSCI_FN_CPU_SUSPEND_64));
    CHECK(!psci_is_supported_fn(0x84000099UL));
    CHECK(!psci_is_supported_fn(0UL));
}

static void resource_policy_contract(void)
{
    const struct res_ext_desc *d;
    struct vm_space sp = { 0 };
    struct stage2_pool_info pool = { 0 };
    struct mem_region ok_mem = { 0x40000000ULL, 0x41000000ULL, 0x00200000ULL, S2_ATTR_NORMAL };
    struct mem_region bad_reboot = { 0x40000000ULL, 0x40800000ULL, 0x00200000ULL, S2_ATTR_NORMAL };

    /* Extension policy matrix. */
    d = res_ext_policy_of(RES_EXT_FPSIMD);
    CHECK(d && d->policy == RES_POLICY_SUPPORTED_CTXSW && d->scrub_on_retire);
    d = res_ext_policy_of(RES_EXT_DEBUG);
    CHECK(d && d->policy == RES_POLICY_VIRTUALIZED && d->mdcr_mask == MDCR_EL2_TDA &&
          d->scrub_on_retire);
    d = res_ext_policy_of(RES_EXT_PMU);
    CHECK(d && d->policy == RES_POLICY_UNTRAPPED_INERT && d->mdcr_mask == 0UL);
    d = res_ext_policy_of(RES_EXT_SVE);
    CHECK(d && d->policy == RES_POLICY_DISABLED_TRAPPED && d->cptr_mask == CPTR_EL2_TZ);
    d = res_ext_policy_of(RES_EXT_TRACE);
    CHECK(d && d->policy == RES_POLICY_DISABLED_TRAPPED && d->cptr_mask == CPTR_EL2_TTA);
    CHECK(res_ext_policy_of(RES_EXT_COUNT) == NULL);

    /* Trap register contract. */
    CHECK(CPTR_EL2_GUEST == 0x001033FFUL);
    CHECK(MDCR_EL2_GUEST == MDCR_EL2_TDA);
    CHECK(res_trap_config_valid(CPTR_EL2_GUEST, MDCR_EL2_GUEST));
    CHECK(res_trap_config_valid(CPTR_EL2_GUEST, MDCR_EL2_GUEST_STRICT_PMU));
    CHECK(!res_trap_config_valid(CPTR_EL2_GUEST & ~CPTR_EL2_TZ, MDCR_EL2_GUEST));
    CHECK(!res_trap_config_valid(CPTR_EL2_GUEST & ~CPTR_EL2_TTA, MDCR_EL2_GUEST));
    CHECK(!res_trap_config_valid(CPTR_EL2_GUEST | CPTR_EL2_TFP, MDCR_EL2_GUEST));
    CHECK(!res_trap_config_valid(CPTR_EL2_GUEST | CPTR_EL2_TCPAC, MDCR_EL2_GUEST));
    CHECK(!res_trap_config_valid(CPTR_EL2_GUEST, MDCR_EL2_GUEST & ~MDCR_EL2_TDA));
    CHECK(!res_trap_config_valid(CPTR_EL2_GUEST, MDCR_EL2_GUEST | 1UL));

    /* Memory sanitization and retention classification matrix. */
    CHECK(res_mem_action_for(RES_MEM_PRIVATE_RAM_INPLACE, RES_XFER_SAME_DOMAIN_REBOOT) ==
          RES_ACT_RETAIN_IMAGE_SCRUB_STATE);
    CHECK(res_mem_action_for(RES_MEM_PRIVATE_RAM_INPLACE, RES_XFER_DIFF_OWNER_REUSE) ==
          RES_ACT_SCRUB_FULL_BEFORE_HANDOFF);
    CHECK(res_mem_action_for(RES_MEM_PRIVATE_RAM_INPLACE, RES_XFER_ACL_REVOKE_OR_PEER_EXIT) ==
          RES_ACT_RETAIN_IMAGE_SCRUB_STATE);
    CHECK(res_mem_action_for(RES_MEM_PRIVATE_RAM_INPLACE, RES_XFER_DIAG_READ) ==
          RES_ACT_INVALID);

    CHECK(res_mem_action_for(RES_MEM_PRIVATE_RAM_RELOADABLE, RES_XFER_SAME_DOMAIN_REBOOT) ==
          RES_ACT_RELOAD_SOURCE_SCRUB_STATE);
    CHECK(res_mem_action_for(RES_MEM_PRIVATE_RAM_RELOADABLE, RES_XFER_DIFF_OWNER_REUSE) ==
          RES_ACT_SCRUB_FULL_BEFORE_HANDOFF);
    CHECK(res_mem_action_for(RES_MEM_PRIVATE_RAM_RELOADABLE, RES_XFER_ACL_REVOKE_OR_PEER_EXIT) ==
          RES_ACT_SCRUB_FULL_BEFORE_HANDOFF);
    CHECK(res_mem_action_for(RES_MEM_PRIVATE_RAM_RELOADABLE, RES_XFER_DIAG_READ) ==
          RES_ACT_INVALID);

    CHECK(res_mem_action_for(RES_MEM_EXPLICIT_SHARED, RES_XFER_SAME_DOMAIN_REBOOT) ==
          RES_ACT_RETAIN_UNMAP_ONLY);
    CHECK(res_mem_action_for(RES_MEM_EXPLICIT_SHARED, RES_XFER_DIFF_OWNER_REUSE) ==
          RES_ACT_SCRUB_FULL_BEFORE_HANDOFF);
    CHECK(res_mem_action_for(RES_MEM_EXPLICIT_SHARED, RES_XFER_ACL_REVOKE_OR_PEER_EXIT) ==
          RES_ACT_RETAIN_UNMAP_ONLY);
    CHECK(res_mem_action_for(RES_MEM_EXPLICIT_SHARED, RES_XFER_DIAG_READ) ==
          RES_ACT_INVALID);

    CHECK(res_mem_action_for(RES_MEM_RETAINED_DIAG, RES_XFER_SAME_DOMAIN_REBOOT) ==
          RES_ACT_RETAIN_PERSISTENT);
    CHECK(res_mem_action_for(RES_MEM_RETAINED_DIAG, RES_XFER_DIFF_OWNER_REUSE) ==
          RES_ACT_RETAIN_PERSISTENT);
    CHECK(res_mem_action_for(RES_MEM_RETAINED_DIAG, RES_XFER_ACL_REVOKE_OR_PEER_EXIT) ==
          RES_ACT_RETAIN_PERSISTENT);
    CHECK(res_mem_action_for(RES_MEM_RETAINED_DIAG, RES_XFER_DIAG_READ) ==
          RES_ACT_RETAIN_PERSISTENT);
    CHECK(res_mem_action_for(RES_MEM_CLASS_COUNT, RES_XFER_DIAG_READ) == RES_ACT_INVALID);
    CHECK(res_mem_action_for(RES_MEM_RETAINED_DIAG, RES_XFER_COUNT) == RES_ACT_INVALID);

    CHECK(!res_mem_may_wipe_on_retire(RES_MEM_PRIVATE_RAM_INPLACE, RES_XFER_SAME_DOMAIN_REBOOT));
    CHECK(res_mem_may_wipe_on_retire(RES_MEM_PRIVATE_RAM_INPLACE, RES_XFER_DIFF_OWNER_REUSE));
    CHECK(res_mem_may_wipe_on_retire(RES_MEM_PRIVATE_RAM_RELOADABLE,
                                     RES_XFER_ACL_REVOKE_OR_PEER_EXIT));
    CHECK(!res_mem_may_wipe_on_retire(RES_MEM_EXPLICIT_SHARED, RES_XFER_ACL_REVOKE_OR_PEER_EXIT));
    CHECK(!res_mem_may_wipe_on_retire(RES_MEM_RETAINED_DIAG, RES_XFER_DIFF_OWNER_REUSE));

    CHECK(!res_mem_must_preserve(RES_MEM_PRIVATE_RAM_INPLACE));
    CHECK(!res_mem_must_preserve(RES_MEM_PRIVATE_RAM_RELOADABLE));
    CHECK(res_mem_must_preserve(RES_MEM_EXPLICIT_SHARED));
    CHECK(res_mem_must_preserve(RES_MEM_RETAINED_DIAG));

    /* Overflow-safe disjointness check. */
    CHECK(res_range_disjoint(0x1000ULL, 0x1000ULL, 0x2000ULL, 0x1000ULL));
    CHECK(!res_range_disjoint(0x1000ULL, 0x1001ULL, 0x2000ULL, 0x1000ULL));
    CHECK(res_range_disjoint(0x1000ULL, 0ULL, 0x1000ULL, 0x1000ULL));
    CHECK(!res_range_disjoint(~0ULL - 0x10ULL, 0x20ULL, 0x10ULL, 0x10ULL));

    /* Stage-2 pool scrub on destroy and .reboot_record exclusion. */
    CHECK(stage2_build_ipa(&sp, 1, 32, &ok_mem, 1, NULL, 0) == 0);
    CHECK(stage2_walk(&sp, ok_mem.ipa) != 0ULL);
    stage2_destroy(&sp);
    stage2_pool_stats(&pool);
    CHECK(pool.used == 0U);
    CHECK(stage2_walk(&sp, ok_mem.ipa) == 0ULL);
    CHECK(stage2_build_ipa(&sp, 1, 32, &bad_reboot, 1, NULL, 0) == -1);
}

static void virtio_latency_contract(void)
{
    struct virtio_lat_stats s;
    struct virtio_host_owner o;

    virtio_lat_reset(&s);
    CHECK(s.calls_ok == 0ULL && s.calls_busy == 0ULL);
    CHECK(s.calls_timeout == 0ULL && s.calls_error == 0ULL);
    CHECK(s.first_err == VIRTIO_IO_OK && s.last_err == VIRTIO_IO_OK);

    /* Phase maxima track independently and ignore smaller or invalid inputs. */
    virtio_lat_record_phase(&s, VIRTIO_LAT_IRQ_OFF, 10ULL);
    virtio_lat_record_phase(&s, VIRTIO_LAT_IRQ_OFF, 4ULL);
    virtio_lat_record_phase(&s, VIRTIO_LAT_LOCK_HOLD, 25ULL);
    virtio_lat_record_phase(&s, VIRTIO_LAT_HW_WAIT, 500ULL);
    virtio_lat_record_phase(&s, VIRTIO_LAT_LOG_OUT, 120ULL);
    virtio_lat_record_phase(&s, VIRTIO_LAT_PHASE_COUNT, 999ULL);
    CHECK(s.max_phase_ticks[VIRTIO_LAT_IRQ_OFF] == 10ULL);
    CHECK(s.max_phase_ticks[VIRTIO_LAT_LOCK_HOLD] == 25ULL);
    CHECK(s.max_phase_ticks[VIRTIO_LAT_HW_WAIT] == 500ULL);
    CHECK(s.max_phase_ticks[VIRTIO_LAT_LOG_OUT] == 120ULL);

    /* OK and BUSY must not latch first_err. */
    virtio_lat_record_outcome(&s, VIRTIO_IO_OK, 30ULL, 0x1ULL, 0ULL, 0ULL);
    virtio_lat_record_outcome(&s, VIRTIO_IO_BUSY, 12ULL, 0x2ULL, 0ULL, 0ULL);
    CHECK(s.calls_ok == 1ULL && s.calls_busy == 1ULL);
    CHECK(s.max_total_ticks == 30ULL);
    CHECK(s.first_err == VIRTIO_IO_OK && s.last_err == VIRTIO_IO_OK);

    /* First real error latches permanently; later timeout updates last_err only. */
    virtio_lat_record_outcome(&s, VIRTIO_IO_INVALID_COMP, 80ULL, 0x42ULL, 0ULL, 0ULL);
    virtio_lat_record_outcome(&s, VIRTIO_IO_TIMEOUT, 1005ULL, 0x99ULL, 1000ULL, 900ULL);
    CHECK(s.calls_error == 1ULL && s.calls_timeout == 1ULL);
    CHECK(s.max_total_ticks == 1005ULL);
    CHECK(s.first_err == VIRTIO_IO_INVALID_COMP);
    CHECK(s.first_err_detail == 0x42ULL);
    CHECK(s.last_err == VIRTIO_IO_TIMEOUT);
    CHECK(s.timeout_ticks_last == 1000ULL);
    CHECK(s.timeout_limit_ticks == 900ULL);

    virtio_lat_reset(&s);
    CHECK(s.max_total_ticks == 0ULL && s.first_err == VIRTIO_IO_OK);
    CHECK(s.calls_error == 0ULL && s.calls_timeout == 0ULL);

    /* Single-inflight host-queue owner state machine. */
    virtio_host_reset_owner(&o);
    CHECK(virtio_host_try_claim(&o) == VIRTIO_IO_OK);
    CHECK(virtio_host_try_claim(&o) == VIRTIO_IO_BUSY);
    virtio_host_release(&o, false);
    CHECK(virtio_host_try_claim(&o) == VIRTIO_IO_OK);
    virtio_host_release(&o, true);
    CHECK(virtio_host_try_claim(&o) == VIRTIO_IO_BAD_REQ);
    virtio_host_reset_owner(&o);
    CHECK(virtio_host_try_claim(&o) == VIRTIO_IO_OK);
    virtio_host_release(&o, false);

    /* Used-ring completion validation. */
    CHECK(virtio_host_check_used(0u, 0u, 0u, 513u, true) == VIRTIO_IO_BUSY);
    CHECK(virtio_host_check_used(1u, 0u, 513u, 513u, true) == VIRTIO_IO_OK);
    CHECK(virtio_host_check_used(2u, 0u, 513u, 513u, true) == VIRTIO_IO_INVALID_COMP);
    CHECK(virtio_host_check_used(1u, 1u, 513u, 513u, true) == VIRTIO_IO_INVALID_COMP);
    CHECK(virtio_host_check_used(1u, 0u, 512u, 513u, true) == VIRTIO_IO_INVALID_COMP);
    CHECK(virtio_host_check_used(1u, 0u, 12u, 513u, false) == VIRTIO_IO_OK);
}

int main(void)
{
    RUN(log_ring);
    RUN(log_filter);
    RUN(log_format);
    RUN(log_ratelimit);
    RUN(stage2);
    RUN(exc_policy);
    RUN(vgic_ctx);
    RUN(psci_lifecycle);
    RUN(resource_policy_contract);
    RUN(virtio_latency_contract);
    RUN(frt);
    RUN(hrtimer);
    RUN(chacha);
    RUN(cpio);
    return 0;
}
