/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"

#define SOCK_MAX 6u
#define SOCK_RX 128u

struct rt_sock {
    u32 used;
    u32 refs;
    u32 state;                    /* 0 idle, 1 listening, 2 connected */
    u32 peer;
    char path[RT_SOCK_PATH];
    u32 r, w, count;
    char rx[SOCK_RX];
    u32 pend_head, pend_tail;
    u32 pend[2];
};

static struct rt_sock socks[SOCK_MAX];

static struct rt_sock *sock_ocb(u32 ocb)
{
    if (ocb == 0 || ocb > SOCK_MAX)
        return NULL;
    return socks[ocb - 1].used ? &socks[ocb - 1] : NULL;
}

static struct rt_sock *sock_alloc(void)
{
    u32 i;

    for (i = 0; i < SOCK_MAX; i++)
        if (!socks[i].used) {
            socks[i].used = 1;
            socks[i].refs = 1;
            socks[i].state = 0;
            socks[i].peer = 0;
            socks[i].path[0] = '\0';
            socks[i].r = socks[i].w = socks[i].count = 0;
            socks[i].pend_head = socks[i].pend_tail = 0;
            return &socks[i];
        }
    return NULL;
}

static void srv_sock(void *arg)
{
    struct rt_fdreq req;
    struct rt_recvinfo ri;
    int chid;
    long r;

    (void)arg;
    chid = rt_msg_ch_create(0);
    if (chid <= 0)
        return;
    if (rt_msg_name_attach("/dev/sock", chid) != 0) {
        rt_msg_ch_destroy(chid);
        return;
    }
    for (;;) {
        if (rt_msg_recv(chid, &req, sizeof(req), RT_WAIT_FOREVER, &ri) != 0)
            continue;
        if (ri.rcvid == 0)
            continue;
        if (ri.len != sizeof(req)) {
            rt_msg_reply(chid, ri.rcvid, NULL, 0, -ES_EINVAL);
            continue;
        }
        if (req.op == RT_FDOP_UDP_OPEN || req.ocb >= RT_UDP_OCB) {
            struct rt_udp_packet packet;

            /* UDP handles come from the process fd table, never raw IPC. */
            r = ri.from_user ? -ES_EPERM : rt_udp_request(&req, &packet);
            if (req.op == RT_FDOP_UDP_RECV && r >= 0)
                rt_msg_reply(chid, ri.rcvid, &packet, sizeof(packet), r);
            else
                rt_msg_reply(chid, ri.rcvid, NULL, 0, r);
            continue;
        }
        r = -22;
        switch (req.op) {
        case RT_FDOP_SOCKET: {
            struct rt_sock *sk = sock_alloc();

            r = sk ? (long)(u32)((sk - socks) + 1) : -12;
            break;
        }
        case RT_FDOP_BIND: {
            struct rt_sock *sk = sock_ocb(req.ocb);
            u32 i;

            if (!sk) {
                r = -9;
                break;
            }
            for (i = 0; i + 1 < RT_SOCK_PATH && i + 1 < RT_FD_DATA &&
                        req.data[i]; i++)
                sk->path[i] = req.data[i];
            sk->path[i] = '\0';
            r = 0;
            break;
        }
        case RT_FDOP_LISTEN: {
            struct rt_sock *sk = sock_ocb(req.ocb);

            if (!sk) {
                r = -9;
                break;
            }
            sk->state = 1;
            r = 0;
            break;
        }
        case RT_FDOP_CONNECT: {
            struct rt_sock *sk = sock_ocb(req.ocb);
            struct rt_sock *ls = NULL;
            u32 i;

            if (!sk) {
                r = -9;
                break;
            }
            for (i = 0; i < SOCK_MAX; i++)
                if (socks[i].used && socks[i].state == 1) {
                    u32 j = 0;

                    while (j + 1 < RT_SOCK_PATH && j + 1 < RT_FD_DATA &&
                           socks[i].path[j] && req.data[j] &&
                           socks[i].path[j] == req.data[j])
                        j++;
                    if (req.data[j] == '\0' && socks[i].path[j] == '\0') {
                        ls = &socks[i];
                        break;
                    }
                }
            if (!ls) {
                r = -2;
                break;
            }
            {
                struct rt_sock *as = sock_alloc();

                if (!as) {
                    r = -12;
                    break;
                }
                if (((ls->pend_tail + 1) & 1u) == ls->pend_head) {
                    as->used = 0;
                    r = -12;
                    break;
                }
                as->state = 2;
                as->peer = req.ocb;
                sk->state = 2;
                sk->peer = (u32)(as - socks) + 1;
                ls->pend[ls->pend_tail] = (u32)(as - socks) + 1;
                ls->pend_tail = (ls->pend_tail + 1) & 1u;
            }
            r = 0;
            break;
        }
        case RT_FDOP_ACCEPT: {
            struct rt_sock *sk = sock_ocb(req.ocb);

            if (!sk || sk->state != 1) {
                r = sk ? -22 : -9;
                break;
            }
            if (sk->pend_head == sk->pend_tail) {
                r = -110;
                break;
            }
            r = (long)sk->pend[sk->pend_head];
            sk->pend_head = (sk->pend_head + 1) & 1u;
            break;
        }
        case RT_FDOP_READ: {
            struct rt_sock *sk = sock_ocb(req.ocb);
            u32 n;

            if (!sk || sk->state != 2) {
                r = sk ? -22 : -9;
                break;
            }
            if (sk->count == 0) {
                r = sk->peer ? -110 : 0;
                break;
            }
            n = req.a > sk->count ? sk->count : req.a;
            if (n > RT_FD_RDATA)
                n = RT_FD_RDATA;
            {
                u32 i;

                for (i = 0; i < n; i++) {
                    req.data[i] = sk->rx[sk->r];
                    sk->r = (sk->r + 1) % SOCK_RX;
                }
                sk->count -= n;
            }
            rt_msg_reply(chid, ri.rcvid, req.data, n, (long)n);
            continue;
        }
        case RT_FDOP_WRITE: {
            struct rt_sock *sk = sock_ocb(req.ocb);
            struct rt_sock *pe;
            u32 n = req.a > RT_FD_DATA ? RT_FD_DATA : req.a;

            if (!sk || sk->state != 2 || !sk->peer) {
                r = -9;
                break;
            }
            pe = sock_ocb(sk->peer);
            if (!pe) {
                r = -32;
                break;
            }
            if (pe->count + n > SOCK_RX) {
                r = -110;
                break;
            }
            {
                u32 i;

                for (i = 0; i < n; i++) {
                    pe->rx[pe->w] = req.data[i];
                    pe->w = (pe->w + 1) % SOCK_RX;
                }
                pe->count += n;
            }
            r = (long)n;
            break;
        }
        case RT_FDOP_POLL: {
            struct rt_sock *sk = sock_ocb(req.ocb);

            if (!sk)
                r = -9;
            else
                r = (long)(sk->count != 0 ? 1 : 0);
            break;
        }
        case RT_FDOP_SHUTDOWN: {
            struct rt_sock *sk = sock_ocb(req.ocb);

            if (!sk) {
                r = -9;
                break;
            }
            if (sk->peer) {
                struct rt_sock *pe = sock_ocb(sk->peer);

                if (pe && pe->peer == (u32)(sk - socks) + 1)
                    pe->peer = 0;
                sk->peer = 0;
            }
            r = 0;
            break;
        }
        case RT_FDOP_DUP: {
            struct rt_sock *sk = sock_ocb(req.ocb);

            if (!sk)
                r = -9;
            else
                sk->refs++, r = 0;
            break;
        }
        case RT_FDOP_CLOSE: {
            struct rt_sock *sk = sock_ocb(req.ocb);

            if (!sk) {
                r = -9;
                break;
            }
            if (sk->refs > 1) {
                sk->refs--;
                r = 0;
                break;
            }
            if (sk->peer) {
                struct rt_sock *pe = sock_ocb(sk->peer);

                if (pe && pe->peer == (u32)(sk - socks) + 1)
                    pe->peer = 0;
            }
            sk->used = 0;
            r = 0;
            break;
        }
        default:
            r = -22;
        }
        rt_msg_reply(chid, ri.rcvid, NULL, 0, r);
    }
}

static int sock_coid(void)
{
    return rt_msg_name_open("/dev/sock");
}

int rt_fd_socket(struct rt_proc *p, int udp)
{
    struct rt_open_file *file;
    struct rt_fdreq req;
    int fd, status;
    u64 d;

    if (udp && (!p || !(p->caps & CAP_NET_UDP)))
        return -ES_EPERM;
    fd = rt_fd_reserve(p, &file);
    if (fd < 0)
        return fd;
    d = rt_daif_save();
    status = sock_coid();
    if (status > 0)
        file->coid = status;
    rt_daif_load(d);
    if (status > 0) {
        fd_zero(&req, sizeof(req));
        req.op = udp ? RT_FDOP_UDP_OPEN : RT_FDOP_SOCKET;
        status = (int)rt_msg_send_fd(NULL, file, &req, NULL, 0, 100u);
    }
    if (status < 0) {
        rt_fd_cancel(p, fd, file);
        return status;
    }
    file->kind = udp ? RT_FILE_UDP : RT_FILE_SOCKET;
    rt_fd_publish(p, fd, file);
    return fd;
}

long rt_fd_udp(struct rt_open_file *file, struct rt_fdreq *req,
               struct rt_udp_packet *reply)
{
    if (!rt_cur->proc || !(rt_cur->proc->caps & CAP_NET_UDP))
        return -ES_EPERM;
    if (!rt_fd_is_udp(file))
        return -ES_EBADF;
    req->ocb = file->ocb;
    return rt_msg_send_fd(file, NULL, req, reply,
                          reply ? sizeof(*reply) : 0, 100u);
}

static long sock_request(struct rt_open_file *file, u32 op, u32 rsv,
                         const char *path)
{
    struct rt_fdreq req;
    u32 i;

    fd_zero(&req, sizeof(req));
    req.op = op;
    req.ocb = file->ocb;
    if (op == RT_FDOP_LISTEN)
        req.a = rsv;
    else
        req.rsv = rsv;
    if (path) {
        for (i = 0; i + 1 < RT_FD_DATA && path[i]; i++)
            req.data[i] = path[i];
    }
    return rt_msg_send_fd(file, NULL, &req, NULL, 0, 100u);
}

static long sock_op(struct rt_proc *p, int fd, u32 op, u32 rsv,
                    const char *path)
{
    struct rt_open_file *file = rt_fd_get(p, fd, NULL);
    long status;

    if (!file)
        return -9;
    status = sock_request(file, op, rsv, path);
    rt_fd_put(file);
    return status;
}

long rt_fd_bind_file(struct rt_open_file *file, const char *path)
{
    return sock_request(file, RT_FDOP_BIND, 0, path);
}

long rt_fd_listen(struct rt_proc *p, int fd, long backlog)
{
    return sock_op(p, fd, RT_FDOP_LISTEN, (u32)backlog, NULL);
}

long rt_fd_connect(struct rt_proc *p, int fd, const char *path)
{
    return sock_op(p, fd, RT_FDOP_CONNECT, 0, path);
}

int rt_fd_accept(struct rt_proc *p, int fd)
{
    struct rt_open_file *listener = rt_fd_get(p, fd, NULL);
    struct rt_open_file *accepted;
    struct rt_fdreq req;
    int newfd, status;
    u64 d;

    if (!listener)
        return -9;
    newfd = rt_fd_reserve(p, &accepted);
    if (newfd < 0) {
        rt_fd_put(listener);
        return newfd;
    }
    d = rt_daif_save();
    status = rt_msg_conn_ref(listener->coid);
    if (status == 0)
        accepted->coid = listener->coid;
    rt_daif_load(d);
    if (status == 0) {
        fd_zero(&req, sizeof(req));
        req.op = RT_FDOP_ACCEPT;
        req.ocb = listener->ocb;
        status = (int)rt_msg_send_fd(listener, accepted, &req, NULL, 0, 100u);
    }
    rt_fd_put(listener);
    if (status < 0) {
        rt_fd_cancel(p, newfd, accepted);
        return status;
    }
    rt_fd_publish(p, newfd, accepted);
    return newfd;
}

long rt_fd_shutdown(struct rt_proc *p, int fd, long how)
{
    return sock_op(p, fd, RT_FDOP_SHUTDOWN, (u32)how, NULL);
}

void rt_sock_boot(void)
{
    if (!rt_task_create("socksrv", srv_sock, NULL, 8))
        rt_puts("srv: socksrv spawn failed\n");
}
