/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "include/rt_fsrv_int.h"

void rt_srv_tty(void *arg)
{
    struct rt_fdreq req;
    struct rt_recvinfo ri;
    int chid;
    long r;

    (void)arg;
    chid = rt_msg_ch_create(0);
    if (chid <= 0)
        return;
    if (rt_msg_name_attach("/dev/tty", chid) != 0) {
        rt_msg_ch_destroy(chid);
        return;
    }
    for (;;) {
        if (rt_msg_recv(chid, &req, sizeof(req), RT_WAIT_FOREVER, &ri) != 0)
            continue;
        if (ri.rcvid == 0)
            continue;
        switch (req.op) {
        case RT_FDOP_OPEN:
            r = (long)rt_srv_ocb_alloc(0);
            break;
        case RT_FDOP_WRITE: {
            u32 n = req.a > RT_FD_DATA ? RT_FD_DATA : req.a;

            rt_puts_n(req.data, n);
            r = (long)n;
            break;
        }
        case RT_FDOP_READ:
            r = 0;
            break;
        case RT_FDOP_CLOSE:
            r = rt_srv_ocb_release((int)req.ocb);
            break;
        case RT_FDOP_DUP:
            r = rt_srv_ocb_ref((int)req.ocb);
            break;
        case RT_FDOP_SEEK:
            r = -22;
            break;
        case RT_FDOP_STAT:
        case RT_FDOP_FSTAT:
            r = ((long)0x2190u) << 32;
            break;
        case RT_FDOP_POLL:
            r = RT_POLLOUT | (rt_rx_pending() ? RT_POLLIN : 0);
            break;
        default:
            r = -22;
        }
        rt_msg_reply(chid, ri.rcvid, NULL, 0, r);
    }
}
