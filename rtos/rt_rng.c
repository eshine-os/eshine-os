/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "timer.h"

#include "rt_chacha20.h"

static unsigned long rng_lock;
static struct {
    u32 key[8];
    u32 counter;
    u64 reseeds;
    enum rt_rng_quality quality;
} rng_state;

/* Keep the first half private as the next key. Counter wrap therefore
 * never continues the stream with the original key. Caller holds rng_lock. */
static void rng_step(u32 block[16], u32 domain)
{
    const u32 nonce[3] = {
        (u32)rng_state.reseeds, (u32)(rng_state.reseeds >> 32), domain
    };

    chacha20_block(block, rng_state.key, rng_state.counter++, nonce);
    for (u32 i = 0; i < 8; i++)
        rng_state.key[i] = block[i];
}

static void rng_clear(u32 block[16])
{
    volatile u32 *p = block;

    for (u32 i = 0; i < 16; i++)
        p[i] = 0;
}

static void rng_reseed(const u8 seed[32], enum rt_rng_quality quality)
{
    u32 block[16];

    for (u32 i = 0; i < 32; i++)
        rng_state.key[i / 4] ^= (u32)seed[i] << (8 * (i % 4));
    rng_state.reseeds++;
    rng_state.counter = 0;
    rng_step(block, 1);
    rng_clear(block);
    if (quality == RT_RNG_HARDWARE)
        rng_state.quality = quality;
}

/* Process UUID allocation can precede the random service. Timer samples
 * and boot configuration diversify the seed but carry no entropy credit. */
static void rng_init_locked(void)
{
    u64 seed[4];

    if (rng_state.reseeds)
        return;
    seed[0] = vtimer_now();
    seed[1] = vtimer_freq();
    seed[2] = ((u64)RT_HZ << 32) | RT_NCPU;
    seed[3] = 0;
    for (u32 i = 0; i < 8; i++) {
        __asm__ volatile("isb" ::: "memory");
        seed[3] = (seed[3] << 8) ^ vtimer_now();
    }
    rng_reseed((const u8 *)seed, RT_RNG_DEGRADED);
}

void rt_rng_entropy_add(const u8 seed[32], enum rt_rng_quality quality)
{
    u64 d = rt_spin_lock(&rng_lock);

    rng_init_locked();
    rng_reseed(seed, quality);
    rt_spin_unlock(&rng_lock, d);
}

void rt_rng_fill(char *buf, u32 len)
{
    while (len) {
        u32 block[16];
        u32 n = len > 32 ? 32 : len;
        u64 d = rt_spin_lock(&rng_lock);

        rng_init_locked();
        rng_step(block, 0);
        rt_spin_unlock(&rng_lock, d);
        for (u32 i = 0; i < n; i++)
            buf[i] = (char)(block[8 + i / 4] >> (8 * (i % 4)));
        rng_clear(block);
        buf += n;
        len -= n;
    }
}

static void srv_random(void *arg)
{
    struct rt_fdreq req;
    struct rt_recvinfo ri;
    char out[RT_FD_RDATA];
    int chid;
    long r;

    (void)arg;
    chid = rt_msg_ch_create(0);
    if (chid <= 0)
        return;
    if (rt_msg_name_attach("/dev/random", chid) != 0) {
        rt_msg_ch_destroy(chid);
        return;
    }
    for (;;) {
        if (rt_msg_recv(chid, &req, sizeof(req), RT_WAIT_FOREVER, &ri) != 0)
            continue;
        if (ri.rcvid == 0)
            continue;
        r = -22;
        switch (req.op) {
        case RT_FDOP_OPEN:
            r = 1;
            break;
        case RT_FDOP_READ: {
            u32 n = req.a;

            if (n > RT_FD_RDATA)
                n = RT_FD_RDATA;
            rt_rng_fill(out, n);
            rt_msg_reply(chid, ri.rcvid, out, n, (long)n);
            continue;
        }
        case RT_FDOP_CLOSE:
        case RT_FDOP_DUP:
            r = 0;
            break;
        default:
            r = -22;
        }
        rt_msg_reply(chid, ri.rcvid, NULL, 0, r);
    }
}

void rt_rng_boot(void)
{
    u64 d = rt_spin_lock(&rng_lock);

    rng_init_locked();
    enum rt_rng_quality quality = rng_state.quality;
    rt_spin_unlock(&rng_lock, d);
    if (quality == RT_RNG_DEGRADED)
        rt_puts("rng: RT_RNG_DEGRADED (no hardware entropy)\n");
    if (!rt_task_create("rngsrv", srv_random, NULL, 8))
        rt_puts("srv: rngsrv spawn failed\n");
}
