/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include "utest.h"
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "kernel/include/types.h"
#include "rtos/include/rt_cpio.h"
#include "rtos/include/rt_hrtimer_heap.h"

#include "../../rtos/drivers/rt_chacha20.h"

/* RFC 8439 section 2.3.2, key bytes 00 through 1f. */
static int rfc8439_block(void)
{
    const uint32_t key[8] = {
        0x03020100, 0x07060504, 0x0b0a0908, 0x0f0e0d0c,
        0x13121110, 0x17161514, 0x1b1a1918, 0x1f1e1d1c
    };
    const uint32_t nonce[3] = { 0x09000000, 0x4a000000, 0 };
    const uint32_t expected[16] = {
        0xe4e7f110, 0x15593bd1, 0x1fdd0f50, 0xc47120a3,
        0xc7f4d1c7, 0x0368c033, 0x9aaa2204, 0x4e6cd4c3,
        0x466482d2, 0x09aa9f07, 0x05d7c214, 0xa2028bd9,
        0xd19c12b5, 0xb94e16de, 0xe883d0cb, 0x4e3c50a2
    };
    uint32_t out[16];

    chacha20_block(out, key, 1, nonce);
    for (unsigned i = 0; i < 16; i++)
        if (out[i] != expected[i])
            return i + 1;
    return 0;
}

void hrtimer(void)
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

void chacha(void)
{
    uint32_t x[16] = {0x11111111, 0x01020304, 0x9b8d6f43, 0x01234567};
    chacha_qr(x, 0, 1, 2, 3);
    CHECK(x[0] == 0xea2a92f4 && x[1] == 0xcb1cf8ce);
    CHECK(x[2] == 0x4581472e && x[3] == 0x5881c4bb);
    CHECK(!rfc8439_block());
}

void cpio(void)
{
    CHECK(rf_hex8("00aB12Ef") == 0xab12ef);
    CHECK(rf_hex8("FFFFFFFF") == UINT32_MAX);
    CHECK(!rf_hex8("g0000001"));
    CHECK(rf_hex8("00000001") == 1);
    CHECK(!rf_hex8("1234567g"));
}
