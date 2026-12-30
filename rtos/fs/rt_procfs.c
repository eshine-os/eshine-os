/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"

#define PF_OCB_MAX 4u

enum { PF_T_TASK = 0, PF_T_MEM, PF_T_CPU, PF_T_IRQ };

struct pf_ocb {
    u32 used;
    u32 type;
    u32 off;
};
static struct pf_ocb pf_ocbs[PF_OCB_MAX];

static u32 pf_num(char *dst, u32 cap, u32 used, u64 v)
{
    char d[24];
    u32 n = 0, i = used;

    if (!v)
        d[n++] = '0';
    while (v && n < sizeof(d))
        { d[n++] = (char)('0' + (v % 10)); v /= 10; }
    while (n && i + 1 < cap)
        dst[i++] = d[--n];
    return i;
}

static u32 pf_str(char *dst, u32 cap, u32 used, const char *s)
{
    u32 i = used;

    while (s && *s && i + 1 < cap)
        dst[i++] = *s++;
    return i;
}

static rt_task_t *pf_task_live(u32 cursor, u32 *out_next)
{
    rt_task_t *pool = rt_pool_base();
    u32 live = 0, i;

    for (i = 0; i < RT_POOL_MAX; i++) {
        if (!rt_task_is_live(&pool[i]))
            continue;
        if (live == cursor) {
            *out_next = live + 1;
            return &pool[i];
        }
        live++;
    }
    *out_next = live;
    return NULL;
}

static u32 pf_line(char *dst, u32 cap, rt_task_t *t)
{
    const char *st = t->state == RT_RUN ? "RUN\n" : "BLK\n";
    u32 i, j;

    for (i = 0; i + 1 < cap && t->name[i]; i++)
        dst[i] = t->name[i];
    if (i + 1 >= cap)
        return 0;
    dst[i++] = ' ';
    {
        char d[4];
        u32 n = 0, p = t->prio;

        if (!p)
            d[n++] = '0';
        while (p && n < 4)
            d[n++] = (char)('0' + p % 10), p /= 10;
        while (n && i + 1 < cap)
            dst[i++] = d[--n];
    }
    dst[i++] = ' ';
    for (j = 0; st[j] && i + 1 < cap; j++)
        dst[i++] = st[j];
    return i;
}

static void handle_procfs(int chid, struct rt_recvinfo ri, struct rt_fdreq req)
{
    long r;
    char out[RT_FD_RDATA];

    r = -22;
    switch (req.op) {
    case RT_FDOP_OPEN: {
        u32 i;
        u32 type = PF_T_TASK;

        if (req.path.name[0] == '/' && req.path.name[1] == 'p' &&
            req.path.name[2] == 'r' && req.path.name[3] == 'o' &&
            req.path.name[4] == 'c') {
            const char *sub = req.path.name + 5;

            if (sub[0] == '\0' || (sub[0] == '/' && sub[1] == '\0'))
                type = PF_T_TASK;
            else if (sub[0] == '/' && sub[1] == 'm' &&
                     sub[2] == 'e' && sub[3] == 'm')
                type = PF_T_MEM;
            else if (sub[0] == '/' && sub[1] == 'c' &&
                     sub[2] == 'p' && sub[3] == 'u')
                type = PF_T_CPU;
            else if (sub[0] == '/' && sub[1] == 'i' &&
                     sub[2] == 'n' && sub[3] == 't')
                type = PF_T_IRQ;
            else {
                r = -2;
                break;
            }
        }
        for (i = 0; i < PF_OCB_MAX; i++)
            if (!pf_ocbs[i].used) {
                pf_ocbs[i].used = 1;
                pf_ocbs[i].type = type;
                pf_ocbs[i].off = 0;
                r = (long)i + 1;
                break;
            }
        if (r == -22)
            r = -12;
        break;
    }
    case RT_FDOP_POLL:
        r = req.ocb && req.ocb <= PF_OCB_MAX && pf_ocbs[req.ocb - 1].used
            ? RT_POLLIN : -ES_EBADF;
        break;
    case RT_FDOP_READ: {
        struct pf_ocb *o = req.ocb && req.ocb <= PF_OCB_MAX &&
            pf_ocbs[req.ocb - 1].used ? &pf_ocbs[req.ocb - 1] : NULL;
        rt_task_t *t;
        u32 next, n;
        u32 cap = req.io.count < RT_FD_RDATA ? req.io.count : RT_FD_RDATA;

        if (!o)
            break;
        r = 0; /* A valid stream can be exhausted. */
        if (o->type == PF_T_MEM) {
            u32 used = rt_as_pages_used();
            u32 tot = 2048u;

            if (o->off == 0)
                n = pf_num(out, cap, pf_str(out, cap, 0,
                          "MemTotal:  "), tot * 4u);
            else if (o->off == 1)
                n = pf_num(out, cap, pf_str(out, cap, 0,
                          "MemFree:   "), (tot - used) * 4u);
            else if (o->off == 2)
                n = pf_num(out, cap, pf_str(out, cap, 0,
                          "MemUsed:   "), used * 4u);
            else
                break;
            o->off++;
            rt_msg_reply(chid, ri.rcvid, out, n, (long)n);
            return;
        }
        if (o->type == PF_T_CPU) {
            if (o->off >= 2u)
                break;
            n = pf_num(out, cap, pf_str(out, cap, 0,
                      "processor\t: "), o->off);
            o->off++;
            rt_msg_reply(chid, ri.rcvid, out, n, (long)n);
            return;
        }
        if (o->type == PF_T_IRQ) {
            u32 intid;
            u64 cnt;

            if (!rt_irq_entry(o->off, &intid, &cnt))
                break;
            if (intid == 27UL)
                n = pf_num(out, cap, pf_str(out, cap, 0,
                          " 27: "), cnt);
            else if (intid == 33UL)
                n = pf_num(out, cap, pf_str(out, cap, 0,
                          " 33: "), cnt);
            else if (intid == 35UL)
                n = pf_num(out, cap, pf_str(out, cap, 0,
                          " 35: "), cnt);
            else if (intid == 0UL)
                n = pf_num(out, cap, pf_str(out, cap, 0,
                          "  0: "), cnt);
            else
                n = pf_num(out, cap, pf_str(out, cap, 0,
                          " ?? : "), cnt);
            o->off++;
            rt_msg_reply(chid, ri.rcvid, out, n, (long)n);
            return;
        }
        t = pf_task_live(o->off, &next);
        if (!t)
            break;
        n = pf_line(out, cap, t);
        o->off = next;
        rt_msg_reply(chid, ri.rcvid, out, n, (long)n);
        return;
    }
    case RT_FDOP_READDIR: {
        rt_task_t *t;
        u32 next, i;

        r = 0;
        t = pf_task_live(req.a, &next);
        if (!t)
            break;
        out[0] = (char)4u;
        for (i = 1; i < RT_FD_RDATA && t->name[i - 1]; i++)
            out[i] = t->name[i - 1];
        if (i < RT_FD_RDATA)
            out[i++] = '\0';
        rt_msg_reply(chid, ri.rcvid, out, i, (long)next);
        return;
    }
    case RT_FDOP_STAT:
        if (req.path.name[0] == '/' && req.path.name[1] == 'p' &&
            req.path.name[2] == 'r' && req.path.name[3] == 'o' &&
            req.path.name[4] == 'c') {
            const char *sub = req.path.name + 5;

            if (sub[0] == '\0' || (sub[0] == '/' && sub[1] == '\0'))
                r = ((long)0x41EDu) << 32;
            else if (sub[0] == '/' &&
                     ((sub[1] == 'm' && sub[2] == 'e' && sub[3] == 'm') ||
                      (sub[1] == 'c' && sub[2] == 'p' && sub[3] == 'u') ||
                      (sub[1] == 'i' && sub[2] == 'n' && sub[3] == 't')))
                r = ((long)0x81A4u) << 32;
            else
                r = -ES_ENOENT;
        } else {
            r = -ES_ENOENT;
        }
        break;
    case RT_FDOP_FSTAT: {
        struct pf_ocb *o = req.ocb && req.ocb <= PF_OCB_MAX &&
            pf_ocbs[req.ocb - 1].used ? &pf_ocbs[req.ocb - 1] : NULL;

        if (!o)
            r = -ES_EBADF;
        else if (o->type == PF_T_TASK)
            r = ((long)0x41EDu) << 32;
        else
            r = ((long)0x81A4u) << 32;
        break;
    }
    case RT_FDOP_CLOSE: {
        struct pf_ocb *o = req.ocb && req.ocb <= PF_OCB_MAX &&
            pf_ocbs[req.ocb - 1].used ? &pf_ocbs[req.ocb - 1] : NULL;

        if (o)
            o->used = 0;
        r = 0;
        break;
    }
    case RT_FDOP_DUP:
        r = 0;
        break;
    default:
        r = -22;
    }
    rt_msg_reply(chid, ri.rcvid, NULL, 0, r);
}

static void srv_procfs(void *arg)
{
    (void)arg;
    rt_fdsrv_run("/proc", handle_procfs, RT_WAIT_FOREVER, NULL);
}

void rt_procfs_boot(void)
{
    if (!rt_task_create("procsrv", srv_procfs, NULL, 8))
        rt_puts("srv: procsrv spawn failed\n");
}
