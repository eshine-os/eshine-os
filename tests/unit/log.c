/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include "utest.h"
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "common/eshine_log.h"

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

void log_filter(void)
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

void log_ring(void)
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

void log_format(void)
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

void log_ratelimit(void)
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
