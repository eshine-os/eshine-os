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

typedef uint64_t u64;
typedef uint32_t u32;
typedef uint8_t u8;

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
    CHECK(stage2_guest_range(0x7000, 4096, 0x8000UL));
    CHECK(!stage2_guest_range(0x7000, 4097, 0x8000UL));
    CHECK(!stage2_guest_range(0x8fff, 1, 0x8000UL));
    CHECK(stage2_guest_range(0x9000, 1, 0x8000UL));
    CHECK(stage2_guest_range((1ULL << 48) - 1, 1, 0x8000UL));
    CHECK(!stage2_guest_range((1ULL << 48) - 1, 2, 0x8000UL));
    CHECK(!stage2_guest_range(1, UINT64_MAX, 0x8000UL));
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
