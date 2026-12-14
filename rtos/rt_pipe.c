/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"

#define PIPE_MAX      4u
#define PIPE_RING     256u
#define PIPE_WAIT     50u

struct rt_pipe {
    u32 used;
    u32 readers, writers;
    u32 r, w, count;
    char ring[PIPE_RING];
};

static struct rt_pipe pipes[PIPE_MAX];
static unsigned long pipe_lock;

static struct rt_pipe *pipe_ocb(u32 ocb, u32 *end)
{
    struct rt_pipe *pp;

    if ((ocb >> 1) == 0 || (ocb >> 1) > PIPE_MAX)
        return NULL;
    pp = &pipes[(ocb >> 1) - 1];
    if (!pp->used)
        return NULL;
    *end = ocb & 1u;
    return pp;
}

static void srv_pipe(void *arg)
{
    struct rt_fdreq req;
    struct rt_recvinfo ri;
    int chid;
    long r;

    (void)arg;
    chid = rt_msg_ch_create(0);
    if (chid <= 0)
        return;
    if (rt_msg_name_attach("/dev/pipe", chid) != 0) {
        rt_msg_ch_destroy(chid);
        return;
    }
    for (;;) {
        u64 d;

        if (rt_msg_recv(chid, &req, sizeof(req), RT_WAIT_FOREVER, &ri) != 0)
            continue;
        if (ri.rcvid == 0)
            continue;
        d = rt_spin_lock(&pipe_lock);
        switch (req.op) {
        case RT_FDOP_POLL: {
            u32 end = 0;
            struct rt_pipe *pp = pipe_ocb(req.ocb, &end);

            r = (!pp || end != 0) ? -9 : (long)(pp->count != 0 ? 1 : 0);
            break;
        }
        case RT_FDOP_READ: {
            u32 end, n = 0;

            {
                struct rt_pipe *pp = pipe_ocb(req.ocb, &end);

                if (!pp || end != 0) {
                    r = -9;
                    break;
                }
                if (pp->count == 0) {
                    if (pp->writers == 0)
                        r = 0;
                    else
                        r = -110;
                    break;
                }
                n = req.a > pp->count ? pp->count : req.a;
                if (n > RT_FD_RDATA)
                    n = RT_FD_RDATA;
            }
            {
                struct rt_pipe *pp = pipe_ocb(req.ocb, &end);
                u32 i;

                for (i = 0; i < n; i++) {
                    req.data[i] = pp->ring[pp->r];
                    pp->r = (pp->r + 1) % PIPE_RING;
                }
                pp->count -= n;
            }
            r = (long)n;
            break;
        }
        case RT_FDOP_WRITE: {
            u32 end, n = req.a > RT_FD_DATA ? RT_FD_DATA : req.a;
            struct rt_pipe *pp = pipe_ocb(req.ocb, &end);

            if (!pp || end != 1) {
                r = -9;
                break;
            }
            if (pp->count + n > PIPE_RING) {
                r = -110;
                break;
            }
            {
                u32 i;

                for (i = 0; i < n; i++) {
                    pp->ring[pp->w] = req.data[i];
                    pp->w = (pp->w + 1) % PIPE_RING;
                }
                pp->count += n;
            }
            r = (long)n;
            break;
        }
        case RT_FDOP_CLOSE: {
            u32 end;
            struct rt_pipe *pp = pipe_ocb(req.ocb, &end);

            if (!pp)
                r = -9;
            else {
                if (end)
                    pp->writers = pp->writers ? pp->writers - 1 : 0;
                else
                    pp->readers = pp->readers ? pp->readers - 1 : 0;
                if (!pp->readers && !pp->writers)
                    pp->used = 0;
            }
            r = 0;
            break;
        }
        case RT_FDOP_DUP: {
            u32 end;
            struct rt_pipe *pp = pipe_ocb(req.ocb, &end);

            if (!pp)
                r = -9;
            else {
                if (end)
                    pp->writers++;
                else
                    pp->readers++;
                r = 0;
            }
            break;
        }
        default:
            r = -22;
        }
        rt_spin_unlock(&pipe_lock, d);
        rt_msg_reply(chid, ri.rcvid,
                     (req.op == RT_FDOP_READ && r > 0) ? req.data : NULL,
                     (req.op == RT_FDOP_READ && r > 0) ? (u32)r : 0, r);
    }
}

void rt_pipe_boot(void)
{
    if (!rt_task_create("pipesrv", srv_pipe, NULL, 8))
        rt_puts("srv: pipesrv spawn failed\n");
}

long rt_pipe_create(struct rt_proc *p)
{
    struct rt_open_file *files[2];
    int fd[2], coid, status;
    u64 d, daif;
    u32 i;

    status = rt_fd_reserve_pair(p, fd, files);
    if (status < 0)
        return status;
    daif = rt_daif_save();
    coid = rt_msg_name_open("/dev/pipe");
    status = coid;
    if (coid <= 0)
        goto out;
    files[0]->coid = coid;
    status = rt_msg_conn_ref(coid);
    if (status < 0)
        goto out;
    files[1]->coid = coid;

    d = rt_spin_lock(&pipe_lock);
    for (i = 0; i < PIPE_MAX; i++)
        if (!pipes[i].used)
            break;
    if (i == PIPE_MAX) {
        rt_spin_unlock(&pipe_lock, d);
        status = -12;
        goto out;
    }
    pipes[i].used = 1;
    pipes[i].readers = 1;
    pipes[i].writers = 1;
    pipes[i].r = pipes[i].w = pipes[i].count = 0;
    files[0]->ocb = (i + 1) << 1;
    files[1]->ocb = files[0]->ocb | 1u;
    files[0]->opened = files[1]->opened = true;
    rt_spin_unlock(&pipe_lock, d);
out:
    rt_daif_load(daif);
    if (status < 0) {
        rt_fd_cancel(p, fd[0], files[0]);
        rt_fd_cancel(p, fd[1], files[1]);
        return status;
    }
    rt_fd_publish_pair(p, fd, files);
    return (long)fd[0] | ((long)fd[1] << 16);
}
