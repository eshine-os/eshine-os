/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef RT_CHACHA20_H
#define RT_CHACHA20_H

#include <stdint.h>

static inline uint32_t chacha_rotl(uint32_t x, unsigned n)
{
    return (x << n) | (x >> (32 - n));
}

static inline void chacha_qr(uint32_t x[16], unsigned a, unsigned b,
                             unsigned c, unsigned d)
{
    x[a] += x[b]; x[d] = chacha_rotl(x[d] ^ x[a], 16);
    x[c] += x[d]; x[b] = chacha_rotl(x[b] ^ x[c], 12);
    x[a] += x[b]; x[d] = chacha_rotl(x[d] ^ x[a], 8);
    x[c] += x[d]; x[b] = chacha_rotl(x[b] ^ x[c], 7);
}

/* RFC 8439 section 2.3. Inputs and output are little-endian words. */
static void chacha20_block(uint32_t out[16], const uint32_t key[8],
                           uint32_t counter, const uint32_t nonce[3])
{
    uint32_t initial[16] = {
        0x61707865, 0x3320646e, 0x79622d32, 0x6b206574,
        key[0], key[1], key[2], key[3], key[4], key[5], key[6], key[7],
        counter, nonce[0], nonce[1], nonce[2]
    };

    for (unsigned i = 0; i < 16; i++)
        out[i] = initial[i];
    for (unsigned round = 0; round < 10; round++) {
        for (unsigned i = 0; i < 4; i++)
            chacha_qr(out, i, 4+i, 8+i, 12+i);
        for (unsigned i = 0; i < 4; i++)
            chacha_qr(out, i, 4+(i+1)%4, 8+(i+2)%4, 12+(i+3)%4);
    }
    for (unsigned i = 0; i < 16; i++)
        out[i] += initial[i];
}

#endif
