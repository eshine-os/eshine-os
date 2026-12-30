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
    u32 pending, backlog;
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
            socks[i].pending = 0;
            return &socks[i];
        }
    return NULL;
}

/* The socket server serializes endpoint and pending queue ownership. */
static void sock_disconnect(struct rt_sock *sk)
{
    struct rt_sock *peer = sock_ocb(sk->peer);

    if (peer && peer->peer == (u32)(sk - socks) + 1)
        peer->peer = 0;
    sk->peer = 0;
}

static void sock_close(struct rt_sock *sk)
{
    if (--sk->refs)
        return;
    while (sk->pending) {
        struct rt_sock *child = sock_ocb(sk->pend[--sk->pending]);

        /* Before accept the listener owns the only server reference. */
        sock_disconnect(child);
        child->used = 0;
    }
    sock_disconnect(sk);
    sk->used = 0;
}

static struct rt_sock *sock_bound(const char *path)
{
    for (u32 i = 0; i < SOCK_MAX; i++) {
        struct rt_sock *sk = &socks[i];

        if (!sk->used || !sk->path[0])
            continue;
        for (u32 j = 0; j < RT_SOCK_PATH && sk->path[j] == path[j]; j++)
            if (!path[j])
                return sk;
    }
    return NULL;
}

static void handle_sock(int chid, struct rt_recvinfo ri, struct rt_fdreq req)
{
    long r;

    if (ri.from_user) {
        rt_msg_reply(chid, ri.rcvid, NULL, 0, -ES_EPERM);
        return;
    }
    if (req.op == RT_FDOP_UDP_OPEN || req.ocb >= RT_UDP_OCB) {
        struct rt_udp_packet packet;

        /* UDP handles come from the process fd table, never raw IPC. */
        r = rt_udp_request(&req, &packet);
        if (req.op == RT_FDOP_UDP_RECV && r >= 0)
            rt_msg_reply(chid, ri.rcvid, &packet, sizeof(packet), r);
        else
            rt_msg_reply(chid, ri.rcvid, NULL, 0, r);
        return;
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
        if (sk->state || sk->path[0] || !req.data[0])
            break;
        if (sock_bound(req.data)) {
            r = -98;
            break;
        }
        for (i = 0; i + 1 < RT_SOCK_PATH && i + 1 < RT_FD_DATA &&
                    req.data[i]; i++)
            sk->path[i] = req.data[i];
        if (req.data[i]) {
            sk->path[0] = 0;
            r = -ES_ENAMETOOLONG;
            break;
        }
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
        if (!sk->path[0] || sk->state == 2)
            break;
        sk->backlog = req.a > 1 ? 2 : 1;
        sk->state = 1;
        r = 0;
        break;
    }
    case RT_FDOP_CONNECT: {
        struct rt_sock *sk = sock_ocb(req.ocb);
        struct rt_sock *ls;

        if (!sk) {
            r = -ES_EBADF;
            break;
        }
        if (sk->state) {
            r = sk->state == 2 ? -106 : -ES_EINVAL;
            break;
        }
        ls = sock_bound(req.data);
        if (!ls || ls->state != 1) {
            r = -2;
            break;
        }
        if (ls->pending >= ls->backlog) {
            r = -ES_EAGAIN;
            break;
        }
        {
            struct rt_sock *as = sock_alloc();

            if (!as) {
                r = -12;
                break;
            }
            as->state = 2;
            as->peer = req.ocb;
            sk->state = 2;
            sk->peer = (u32)(as - socks) + 1;
            ls->pend[ls->pending++] = sk->peer;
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
        if (!sk->pending) {
            r = -110;
            break;
        }
        r = sk->pend[0];
        if (--sk->pending)
            sk->pend[0] = sk->pend[1];
        break;
    }
    case RT_FDOP_READ: {
        char out[RT_FD_RDATA];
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
        if (n > sizeof(out))
            n = sizeof(out);
        {
            u32 i;

            for (i = 0; i < n; i++) {
                out[i] = sk->rx[sk->r];
                sk->r = (sk->r + 1) % SOCK_RX;
            }
            sk->count -= n;
        }
        rt_msg_reply(chid, ri.rcvid, out, n, (long)n);
        return;
    }
    case RT_FDOP_WRITE: {
        struct rt_sock *sk = sock_ocb(req.ocb);
        struct rt_sock *pe;
        u32 n = req.a > RT_FD_DATA ? RT_FD_DATA : req.a;

        if (!sk || sk->state != 2) {
            r = -9;
            break;
        }
        pe = sock_ocb(sk->peer);
        if (!pe) {
            r = -ES_EPIPE;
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
        else if (sk->state == 1)
            r = sk->pending ? RT_POLLIN : 0;
        else if (sk->state == 2) {
            struct rt_sock *peer = sock_ocb(sk->peer);

            r = sk->count ? RT_POLLIN : 0;
            if (!peer)
                r |= RT_POLLIN | RT_POLLHUP;
            else if (peer->count < SOCK_RX)
                r |= RT_POLLOUT;
        } else
            r = 0;
        break;
    }
    case RT_FDOP_SHUTDOWN: {
        struct rt_sock *sk = sock_ocb(req.ocb);

        if (!sk) {
            r = -9;
            break;
        }
        if (sk->state != 2)
            break;
        sock_disconnect(sk);
        r = 0;
        break;
    }
    case RT_FDOP_FSTAT:
        r = ((long)0xC1B6u) << 32;
        break;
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
        sock_close(sk);
        r = 0;
        break;
    }
    default:
        r = -22;
    }
    rt_msg_reply(chid, ri.rcvid, NULL, 0, r);
}

static void srv_sock(void *arg)
{
    (void)arg;
    rt_fdsrv_run("/dev/sock", handle_sock, RT_WAIT_FOREVER, NULL);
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
