/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include "../../rtos/drivers/rt_chacha20.h"

/* RFC 8439 section 2.3.2, key bytes 00 through 1f. */
int main(void)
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
