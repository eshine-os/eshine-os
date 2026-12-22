/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "eshine_log.h"

#define SLOG_RING 16u
#define SLOG_LINE 44u
#define SLOG_WARN 2u
#define SLOG_TICKS 100u

struct slog_slot {
    u32 len;
    char level;                  /* 0 info, 1 notice, 2 warning, 3 error */
    char text[SLOG_LINE];
};
static struct slog_slot slog_ring[SLOG_RING];
static u32 slog_head;
static u32 slog_count;

#define SLOG_OCB_MAX 4u
struct slog_ocb {
    u32 used;
    u32 off;
};
static struct slog_ocb slog_ocbs[SLOG_OCB_MAX];

static const char slog_ch[] = { '?', 'N', 'W', 'E' };

#define SLOG_ROTATE_AT 3584u
#define SLOG_GEN_NAMES 2u

static const char *slog_gen_path[SLOG_GEN_NAMES] = {
    "/var/log/slog", "/var/log/slog.1"
};
static int  slog_coid;
static u32  slog_ocb_cur;
static u32  slog_fsz;
static u32  slog_gen;
static u32  slog_kcursor;
static u32  slog_echo = 1;

static void slog_req_zero(struct rt_fdreq *req)
{
    u32 i;

    for (i = 0; i < sizeof(*req) / 4u; i++)
        ((u32 *)req)[i] = 0;
}

static long slog_req(u32 op, u32 a, u32 ocb, u32 rsv, const char *path,
                     const char *wdata, u32 wlen, char *rdata, u32 rlen)
{
    struct rt_fdreq req;
    long r;

    slog_req_zero(&req);
    req.op = op;
    req.a = a;
    req.ocb = ocb;
    req.rsv = rsv;
    if (path) {
        u32 i;

        for (i = 0; i + 1 < RT_FD_DATA && path[i]; i++)
            req.data[i] = path[i];
        req.data[i] = '\0';
    } else if (wdata) {
        u32 i;

        for (i = 0; i < wlen && i < RT_FD_DATA; i++)
            req.data[i] = wdata[i];
        req.a = wlen;
    }
    r = rt_msg_send(slog_coid, &req, sizeof(req), rdata, rlen, SLOG_TICKS);
    return r;
}

static void slog_file_append(const char *buf, u32 len)
{
    while (len) {
        u32 n = len > RT_FD_DATA ? RT_FD_DATA : len;
        long r;

        if (slog_fsz + n > SLOG_ROTATE_AT) {
            slog_req(RT_FDOP_CLOSE, 0, slog_ocb_cur, 0, NULL, NULL, 0,
                     NULL, 0);
            slog_req(RT_FDOP_UNLINK, 0, 0, 0, slog_gen_path[slog_gen ^ 1],
                     NULL, 0, NULL, 0);
            r = slog_req(RT_FDOP_CREATE, 0, 0, 0, slog_gen_path[slog_gen ^ 1],
                         NULL, 0, NULL, 0);
            if (r < 0)
                return;
            slog_ocb_cur = (u32)r;
            slog_gen ^= 1u;
            slog_fsz = 0;
        }
        r = slog_req(RT_FDOP_WRITE, n, slog_ocb_cur, 0, NULL, buf, n,
                     NULL, 0);
        if (r < 0)
            return;
        buf += n;
        len -= n;
        slog_fsz += n;
    }
}

static u32 slog_gen_size(u32 gen)
{
    long st = slog_req(RT_FDOP_STAT, 0, 0, 0, slog_gen_path[gen],
                       NULL, 0, NULL, 0);

    return st > 0 ? (u32)st : 0;
}

static void slog_store_ready(void)
{
    long o;

    if (slog_coid)
        return;
    slog_coid = rt_msg_name_open("/dev/ramfs");
    if (slog_coid <= 0) {
        slog_coid = 0;
        return;
    }
    o = slog_req(RT_FDOP_OPEN, 0, 0, 0, slog_gen_path[slog_gen],
                 NULL, 0, NULL, 0);
    if (o >= 0) {
        slog_ocb_cur = (u32)o;
        slog_req(RT_FDOP_SEEK, 0, slog_ocb_cur, 2u, NULL, NULL, 0,
                 NULL, 0);
    } else {
        o = slog_req(RT_FDOP_CREATE, 0, 0, 0, slog_gen_path[slog_gen],
                     NULL, 0, NULL, 0);
        if (o >= 0)
            slog_ocb_cur = (u32)o;
    }
    if (o >= 0)
        slog_fsz = slog_gen_size(slog_gen);
}

static void slog_klog_flush(void)
{
    static char kbuf[128];
    u32 n;

    slog_store_ready();
    if (!slog_coid)
        return;
    do {
        log_ring_lock();
        n = eshine_log_ring_delta(kbuf, sizeof(kbuf), &slog_kcursor);
        log_ring_unlock();
        if (n)
            slog_file_append(kbuf, n);
    } while (n == sizeof(kbuf));
}

static void srv_slog(void *arg)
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
    if (rt_msg_name_attach("/dev/slog", chid) != 0) {
        rt_msg_ch_destroy(chid);
        return;
    }
    /*
     * Defer opening the log until first use to avoid competing with stdio
     * setup at boot.
     */
    for (;;) {
        if (rt_msg_recv(chid, &req, sizeof(req), 100u, &ri) != 0) {
            if (slog_coid > 0)
                slog_klog_flush();
            continue;
        }
        if (ri.rcvid == 0)
            continue;
        r = -22;
        switch (req.op) {
        case RT_FDOP_OPEN: {
            u32 i;

            for (i = 0; i < SLOG_OCB_MAX; i++)
                if (!slog_ocbs[i].used) {
                    slog_ocbs[i].used = 1;
                    slog_ocbs[i].off = 0;
                    r = (long)i + 1;
                    break;
                }
            if (r == -22)
                r = -12;
            break;
        }
        case RT_FDOP_WRITE: {
            struct slog_slot *s;
            u32 n = req.io.count, i;

            if (n == 0 || n > RT_FD_DATA)
                break;
            s = &slog_ring[slog_head];
            s->level = (char)(req.io.bytes[0] & 3);
            s->len = n - 1 > SLOG_LINE - 1 ? SLOG_LINE - 1 : n - 1;
            for (i = 0; i < s->len; i++)
                s->text[i] = req.io.bytes[1 + i];
            s->text[s->len] = '\0';
            if (slog_count < SLOG_RING)
                slog_count++;
            {
                char fline[SLOG_LINE + 12];
                u32 j = 0;

                fline[j++] = 'S'; fline[j++] = ' ';
                fline[j++] = '['; fline[j++] = slog_ch[(u32)s->level & 3];
                fline[j++] = ']'; fline[j++] = ' ';
                for (i = 0; i < s->len; i++)
                    fline[j++] = s->text[i];
                fline[j++] = '\n';
                slog_store_ready();
                if (slog_coid)
                    slog_file_append(fline, j);
            }
            slog_klog_flush();
            if (slog_echo && (u32)s->level >= SLOG_WARN) {
                char echo[SLOG_LINE + 12];
                u32 j = 0;

                echo[j++] = 's'; echo[j++] = 'l'; echo[j++] = 'o';
                echo[j++] = 'g'; echo[j++] = ':'; echo[j++] = ' ';
                echo[j++] = '['; echo[j++] = slog_ch[(u32)s->level & 3];
                echo[j++] = ']'; echo[j++] = ' ';
                for (i = 0; i < s->len; i++)
                    echo[j++] = s->text[i];
                echo[j++] = '\n';
                rt_puts_n(echo, j);
            }
            slog_head = (slog_head + 1) % SLOG_RING;
            r = (long)n;
            break;
        }
        case RT_FDOP_READ: {
            struct slog_ocb *o = req.ocb && req.ocb <= SLOG_OCB_MAX &&
                slog_ocbs[req.ocb - 1].used ? &slog_ocbs[req.ocb - 1] : NULL;
            struct slog_slot *s;
            u32 i, n = 0;

            if (!o)
                break;
            r = 0;
            if (o->off >= slog_count)
                break;
            s = &slog_ring[(slog_head + SLOG_RING - slog_count +
                            o->off) % SLOG_RING];
            out[n++] = '[';
            out[n++] = slog_ch[(u32)s->level & 3];
            out[n++] = ']';
            out[n++] = ' ';
            for (i = 0; i < s->len && n < RT_FD_RDATA - 1; i++)
                out[n++] = s->text[i];
            out[n++] = '\n';
            o->off++;
            rt_msg_reply(chid, ri.rcvid, out, n, (long)n);
            continue;
        }
        case RT_FDOP_STAT:
            r = ((long)0x81A4u) << 32;
            break;
        case RT_FDOP_CLOSE: {
            struct slog_ocb *o = req.ocb && req.ocb <= SLOG_OCB_MAX &&
                slog_ocbs[req.ocb - 1].used ? &slog_ocbs[req.ocb - 1] : NULL;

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
}

void k_logctrl(const char *uargs)
{
    char w[12];
    u32 n = 0, i;

    while (uargs[n] == ' ')
        uargs++;
    while (uargs[n] && uargs[n] != ' ' && n < sizeof(w) - 1)
        n++;
    for (i = 0; i < n; i++)
        w[i] = uargs[i];
    w[n] = '\0';
    if (w[0] == 'f' && w[1] == 'l' && w[2] == 'u' && w[3] == 's'
        && w[4] == 'h' && n == 5) {
        u32 before;

        before = slog_kcursor;
        slog_klog_flush();
        rt_puts_u64("logctrl: flushed, kcursor ", before, " -> ");
        rt_puts_u64("", slog_kcursor, ", fsz ");
        rt_puts_u64("", slog_fsz, "\n");
        return;
    }
    if (w[0] == 'e' && w[1] == 'c' && w[2] == 'h' && w[3] == 'o'
        && n == 4) {
        const char *p = uargs + n;

        while (*p == ' ')
            p++;
        if (p[0] == 'o' && p[1] == 'n' && (p[2] == ' ' || p[2] == '\0')) {
            slog_echo = 1;
            rt_puts("logctrl: echo on\n");
            return;
        }
        if (p[0] == 'o' && p[1] == 'f' && p[2] == 'f'
            && (p[3] == ' ' || p[3] == '\0')) {
            slog_echo = 0;
            rt_puts("logctrl: echo off\n");
            return;
        }
        rt_puts("usage: logctrl echo on|off\n");
        return;
    }
    if (n == 0 || (w[0] == 's' && w[1] == 't' && w[2] == 'a'
                   && w[3] == 't' && n == 4)) {
        rt_puts("slog files:\n");
        rt_puts_u64("  ", slog_gen_size(0), " B  /var/log/slog\n");
        rt_puts_u64("  ", slog_gen_size(1), " B  /var/log/slog.1\n");
        rt_puts_u64("  kcursor ", slog_kcursor, ", gen ");
        rt_puts_u64("", slog_gen, ", echo ");
        rt_puts(slog_echo ? "on\n" : "off\n");
        return;
    }
    rt_puts("usage: logctrl [flush|stat|echo on|off]\n");
}

void rt_slog_boot(void)
{
    if (!rt_task_create("slogsrv", srv_slog, NULL, 8))
        rt_puts("srv: slogsrv spawn failed\n");
}
