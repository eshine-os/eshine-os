/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "miniuart.h"
#include "gic.h"
#include "virtio.h"

#define BLK_OCB_MAX 4u

struct blk_ocb {
    u32 used;
    u32 refs;
    u64 off;
};

static struct blk_ocb blk_ocbs[BLK_OCB_MAX];
static char blk_sec[512];

static struct blk_ocb *blk_ocb_alloc(void)
{
    u32 i;

    for (i = 0; i < BLK_OCB_MAX; i++)
        if (!blk_ocbs[i].used) {
            blk_ocbs[i].used = 1;
            blk_ocbs[i].refs = 1;
            blk_ocbs[i].off = 0;
            return &blk_ocbs[i];
        }
    return NULL;
}

static struct blk_ocb *blk_ocb_get(u32 id)
{
    return id && id <= BLK_OCB_MAX && blk_ocbs[id - 1].used
        ? &blk_ocbs[id - 1] : NULL;
}

static void srv_blkdev(void *arg)
{
    struct rt_fdreq req;
    struct rt_recvinfo ri;
    int chid;
    long r;

    (void)arg;
    chid = rt_msg_ch_create(0);
    if (chid <= 0)
        return;
    if (rt_msg_name_attach("/dev/blk", chid) != 0) {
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
        case RT_FDOP_OPEN: {
            struct blk_ocb *o = blk_ocb_alloc();

            r = o ? (long)(o - blk_ocbs) + 1 : -12;
            break;
        }
        case RT_FDOP_READ: {
            char out[RT_FD_RDATA];
            struct blk_ocb *o = blk_ocb_get(req.ocb);
            u32 insec = (u32)(o ? o->off % 512 : 0);
            u32 n = req.a;

            if (!o || n > sizeof(out) || o->off >= 64 * 512) {
                r = o ? -22 : -9;
                break;
            }
            if (insec + n > 512) {
                r = -22;
                break;
            }
            if (rt_blk_rw(0, o->off / 512, blk_sec, 50) != 0) {
                r = -5;
                break;
            }
            {
                u32 i;

                for (i = 0; i < n; i++)
                    out[i] = blk_sec[insec + i];
            }
            o->off += n;
            rt_msg_reply(chid, ri.rcvid, out, n, (long)n);
            continue;
        }
        case RT_FDOP_WRITE: {
            struct blk_ocb *o = blk_ocb_get(req.ocb);
            u32 n = req.a > RT_FD_DATA ? RT_FD_DATA : req.a;
            u32 insec = (u32)(o ? o->off % 512 : 0);

            if (!o) {
                r = -9;
                break;
            }
            if (o->off >= 64 * 512 || insec + n > 512) {
                r = -22;
                break;
            }
            if (rt_blk_rw(0, o->off / 512, blk_sec, 50) != 0) {
                r = -5;
                break;
            }
            {
                u32 i;

                for (i = 0; i < n; i++)
                    blk_sec[insec + i] = req.data[i];
                if (rt_blk_rw(1, o->off / 512, blk_sec, 50) != 0) {
                    r = -5;
                    break;
                }
            }
            o->off += n;
            r = (long)n;
            break;
        }
        case RT_FDOP_SEEK: {
            struct blk_ocb *o = blk_ocb_get(req.ocb);

            if (!o) {
                r = -9;
                break;
            }
            if (req.rsv == 1u)
                o->off += req.a;
            else if (req.rsv == 2u)
                o->off = 64 * 512 - req.a > 64 * 512 ? 0 : 64 * 512 - req.a;
            else
                o->off = req.a;
            r = (long)o->off;
            break;
        }
        case RT_FDOP_FSTAT:
            r = ((long)0x6180u) << 32;
            break;
        case RT_FDOP_CLOSE: {
            struct blk_ocb *o = blk_ocb_get(req.ocb);

            if (!o) {
                r = -9;
                break;
            }
            if (o->refs)
                o->refs--;
            if (!o->refs)
                o->used = 0;
            r = 0;
            break;
        }
        case RT_FDOP_DUP: {
            struct blk_ocb *o = blk_ocb_get(req.ocb);

            if (!o) {
                r = -9;
                break;
            }
            o->refs++;
            r = 0;
            break;
        }
        default:
            r = -22;
        }
        rt_msg_reply(chid, ri.rcvid, NULL, 0, r);
    }
}

int guest_blk_wait(const volatile unsigned int *done, u64 ticks)
{
    u64 start = rt_ticks;

    while (!*done) {
        if (rt_ticks - start >= ticks)
            return 0;
        rt_sleep_ticks(1);
    }
    return 1;
}

int rt_blk_rw(u32 type, u64 sector, void *buf512, u32 ticks)
{
    return virtio_blk_rw(type, sector, buf512, ticks) == 0 ? 0 : -5;
}

int rt_blk_boot(void)
{
    return virtio_blk_init();
}

void rt_blk_srv_boot(void)
{
    rt_irq_register(GUEST_INTID_VIRTIO, virtio_isr, 0);
    if (!rt_task_create("blksrv", srv_blkdev, NULL, 8))
        rt_puts("srv: blksrv spawn failed\n");
}
