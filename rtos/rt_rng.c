/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "timer.h"

static u64 rng_state;

void rt_rng_fill(char *buf, u32 len)
{
    u32 i;
    u64 x;

    if (!rng_state)
        rng_state = vtimer_now() | 1;
    x = rng_state ^ (rt_ticks << 16);
    x ^= vtimer_now() & 0xffffULL;
    for (i = 0; i < len; i++) {
        x ^= x >> 12;
        x ^= x << 25;
        x ^= x >> 27;
        buf[i] = (char)(x * 2685821657736338717ULL >> 24);
    }
    rng_state = x * 6364136223846793005ULL + 1442695040888963407ULL;
}

static void srv_random(void *arg)
{
    struct rt_fdreq req;
    struct rt_recvinfo ri;
    char out[RT_FD_RDATA];
    int chid;
    long r;

    (void)arg;
    rng_state = vtimer_now() | 1;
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
    if (!rt_task_create("rngsrv", srv_random, NULL, 8))
        rt_puts("srv: rngsrv spawn failed\n");
}
