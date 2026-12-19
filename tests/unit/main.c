/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include "utest.h"
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
typedef uint64_t u64;
typedef uint32_t u32;
typedef uint8_t u8;
#include "rtos/include/rt_timer.h"

#define main rfc8439_block
#include "tools/verify/chacha20_test.c"
#undef main

/* Single CPU, synthetic reboot page and deterministic clock. */
#define __reboot_page 0x8000UL
#define SCHED_MAJOR_FRAME_TICKS 10UL
static u64 now, cpu_acct_start[1];
static bool cpu_acct_active[1];
static u64 timer_now_cycles(void) { return now; }
static u64 timer_tick_cycles(void) { return 100; }
static u64 frt_lock(u32 id) { return id; }
static void frt_unlock(u32 id, u64 flags) { CHECK(id == flags); }
#include "slices.inc"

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

static void stage2(void)
{
    CHECK(guest_range(0x7000, 4096));
    CHECK(!guest_range(0x7000, 4097));
    CHECK(!guest_range(0x8fff, 1));
    CHECK(guest_range(0x9000, 1));
    CHECK(guest_range((1ULL << 48) - 1, 1));
    CHECK(!guest_range((1ULL << 48) - 1, 2));
    CHECK(!guest_range(1, UINT64_MAX));
}

static void frt(void)
{
    struct vm_frt *f = vm_frt;
    f->budget_cycles = 200;
    f->budget_ticks = 2;
    cpu_acct_active[0] = true;
    now = 100;
    CHECK(!frt_account_cpu(0, 0, true, false));
    now = 200;
    CHECK(frt_account_cpu(0, 0, true, false));
    now = 950;
    CHECK(frt_account_cpu(0, 0, false, false) && f->throttled == 1);
    now = 1020;
    CHECK(!frt_account_cpu(0, 0, false, true));
    CHECK(f->last_used_cycles == 1000 && f->used_cycles == 20);
    CHECK(!f->throttled_frame && !cpu_acct_active[0]);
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
    RUN(stage2);
    RUN(frt);
    RUN(hrtimer);
    RUN(chacha);
    RUN(cpio);
    return 0;
}
