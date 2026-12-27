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
#include "hypervisor/kernel/include/frt_acct.h"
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

int main(void)
{
    RUN(log_ring);
    RUN(log_filter);
    RUN(log_format);
    RUN(log_ratelimit);
    RUN(stage2);
    RUN(frt);
    RUN(hrtimer);
    RUN(chacha);
    RUN(cpio);
    return 0;
}
