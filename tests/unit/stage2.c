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
#include "hypervisor/arch/arm64/mm/stage2_range.h"

u32 s2_test_hw_parange = 2U; /* 40-bit PA (Cortex-A57 default) */
u64 s2_test_reserved_page = 0x409ff000ULL;
u32 s2_test_tlbi_count;
u64 s2_test_last_tlbi_ipa;
u64 s2_test_last_tlbi_vtcr;

void stage2(void)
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
