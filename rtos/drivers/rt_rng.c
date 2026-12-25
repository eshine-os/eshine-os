/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "timer.h"

#include "rt_chacha20.h"

#define VRNG_BASE          PLAT_GUEST_VIRTIO_RNG_IPA
#define VRNG_REG_MAGIC     0x00u
#define VRNG_REG_VERSION   0x04u
#define VRNG_REG_DEVICE_ID 0x08u
#define VRNG_REG_DRV_FEAT  0x20u
#define VRNG_REG_QUEUE_SEL 0x30u
#define VRNG_REG_QUEUE_NUM 0x38u
#define VRNG_REG_QUEUE_ALN 0x3Cu
#define VRNG_REG_QUEUE_PFN 0x40u
#define VRNG_REG_NOTIFY    0x50u
#define VRNG_REG_INT_ACK   0x64u
#define VRNG_REG_STATUS    0x70u
#define VRNG_QNUM          8u

struct vrng_desc {
    u64 addr;
    u32 len;
    u16 flags;
    u16 next;
};

struct vrng_ring {
    struct vrng_desc desc[VRNG_QNUM];
    volatile u16 avail_flags;
    volatile u16 avail_idx;
    volatile u16 avail_ring[VRNG_QNUM];
    volatile u16 avail_used_event;
    u8 pad[4096 - 16 * VRNG_QNUM - 6 - 2 * VRNG_QNUM];
    volatile u16 used_flags;
    volatile u16 used_idx;
    volatile struct { u32 id; u32 len; } used_ring[VRNG_QNUM];
} __attribute__((aligned(4096)));

static struct vrng_ring vrng_vq;

static inline u32 vrng_rd(u32 off)
{
    u32 v;

    __asm__ volatile("ldr %w0, [%1]" : "=r"(v)
                     : "r"(VRNG_BASE + (u64)off) : "memory");
    return v;
}

static inline void vrng_wr(u32 off, u32 v)
{
    __asm__ volatile("str %w0, [%1]" :: "r"(v),
                     "r"(VRNG_BASE + (u64)off) : "memory");
}

static void vrng_seed_from_device(void)
{
    static u8 hw_seed[32] __attribute__((aligned(16)));
    volatile u8 *vp = hw_seed;
    u8 acc = 0;

    if (vrng_rd(VRNG_REG_MAGIC) != 0x74726976u ||
        vrng_rd(VRNG_REG_VERSION) != 1u ||
        vrng_rd(VRNG_REG_DEVICE_ID) != 4u)
        return;

    {
        u8 *rp = (u8 *)&vrng_vq;

        for (u32 i = 0; i < sizeof(vrng_vq); i++)
            rp[i] = 0u;
    }
    vrng_wr(VRNG_REG_STATUS, 0u);
    vrng_wr(VRNG_REG_STATUS, 3u);
    vrng_wr(VRNG_REG_DRV_FEAT, 0u);
    vrng_wr(VRNG_REG_QUEUE_SEL, 0u);
    vrng_wr(VRNG_REG_QUEUE_NUM, VRNG_QNUM);
    vrng_wr(VRNG_REG_QUEUE_ALN, 4096u);
    vrng_wr(VRNG_REG_QUEUE_PFN, (u32)((u64)(unsigned long)&vrng_vq >> 12));
    vrng_wr(VRNG_REG_STATUS, 7u);

    vrng_vq.desc[0].addr = (u64)(unsigned long)hw_seed;
    vrng_vq.desc[0].len = sizeof(hw_seed);
    vrng_vq.desc[0].flags = 2u; /* VIRTQ_DESC_F_WRITE */
    vrng_vq.desc[0].next = 0u;
    vrng_vq.avail_ring[0] = 0u;
    __asm__ volatile("dmb ishst" ::: "memory");
    vrng_vq.avail_idx = 1u;
    __asm__ volatile("dmb ishst" ::: "memory");
    vrng_wr(VRNG_REG_NOTIFY, 0u);
    __asm__ volatile("dmb ishld" ::: "memory");

    if (vrng_vq.used_idx == 1u && vrng_vq.used_ring[0].len == sizeof(hw_seed)) {
        for (u32 i = 0; i < sizeof(hw_seed); i++)
            acc |= hw_seed[i];
        if (acc != 0u)
            rt_rng_entropy_add(hw_seed, RT_RNG_HARDWARE);
    }
    vrng_wr(VRNG_REG_INT_ACK, 1u);
    for (u32 i = 0; i < sizeof(hw_seed); i++)
        vp[i] = 0u;
}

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
        case RT_FDOP_FSTAT:
            r = ((long)0x21A4u) << 32;
            break;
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
    vrng_seed_from_device();
    u64 d = rt_spin_lock(&rng_lock);

    rng_init_locked();
    enum rt_rng_quality quality = rng_state.quality;
    rt_spin_unlock(&rng_lock, d);
    if (quality == RT_RNG_HARDWARE)
        rt_puts("rng: virtio-rng entropy seeded\n");
    else
        rt_puts("rng: RT_RNG_DEGRADED (no hardware entropy)\n");
    if (!rt_task_create("rngsrv", srv_random, NULL, 8))
        rt_puts("srv: rngsrv spawn failed\n");
}
