/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "sys_internal.h"

/* Slot numbers are reserved for kernel service entry points. */
static int user_channel(u64 handle)
{
    return rt_cur->proc && handle > RT_CH_MAX && handle <= 0x7fffffff ?
           (int)handle : 0;
}

long sys_ch_create(u64 *frame)
{
    return rt_msg_user_create((u32)FR(0));
}

long sys_ch_destroy(u64 *frame)
{
    return rt_msg_ch_destroy(user_channel(FR(0)));
}

long sys_name_attach(u64 *frame)
{
    char kpath[RT_NAME_PATH];
    int err = sys_copy_in_str_strict(kpath, FR(0), sizeof(kpath));

    if (err)
        return err;
    return rt_msg_name_attach(kpath, user_channel(FR(1)));
}

long sys_name_detach(u64 *frame)
{
    char kpath[RT_NAME_PATH];
    int err = sys_copy_in_str_strict(kpath, FR(0), sizeof(kpath));

    if (err)
        return err;
    return rt_msg_user_unlink(kpath);
}

long sys_name_open(u64 *frame)
{
    char kpath[RT_NAME_PATH];
    int err = sys_copy_in_str_strict(kpath, FR(0), sizeof(kpath));

    if (err)
        return err;
    return rt_msg_user_open(kpath);
}

long sys_conn_detach(u64 *frame)
{
    return rt_msg_user_detach((int)FR(0));
}

/*
 * IPC holds its queue lock while moving kernel buffers. User copies occur
 * outside the lock and can fail through the uaccess fixups.
 */
long sys_msg_send(u64 *frame)
{
    const void *sbuf = (const void *)FR(1);
    void *rbuf = (void *)FR(3);
    u32 slen = (u32)FR(2), rlen = (u32)FR(4), copied = 0;
    char request[RT_MSG_LONG], reply[RT_MSG_BYTES];
    long r;

    if (slen > sizeof(request) || rlen > sizeof(reply))
        return -ES_EINVAL;
    if ((slen && (!sys_access_ok(sbuf, slen) || rt_copy_from_user(request, sbuf, slen))) ||
        (rlen && !sys_access_ok(rbuf, rlen)))
        return -ES_EFAULT;
    r = rt_msg_send_user((int)FR(0), request, slen, reply, rlen, FR(5), &copied);
    if (copied && rt_copy_to_user(rbuf, reply, copied))
        return -ES_EFAULT;
    return r;
}

long sys_msg_recv(u64 *frame)
{
    int chid = user_channel(FR(0));
    void *buf = (void *)FR(1);
    u32 buflen = (u32)FR(2), copied;
    struct rt_recvinfo ki, *uinfo = (struct rt_recvinfo *)FR(4);
    char request[RT_MSG_LONG];
    long r;

    if ((buflen && !sys_access_ok(buf, buflen)) || !sys_access_ok(uinfo, sizeof(ki)))
        return -ES_EFAULT;
    r = rt_msg_recv(chid, request, buflen, FR(3), &ki);
    if (r < 0)
        return r;
    ki.from_user = 0;
    copied = ki.len < buflen ? ki.len : buflen;
    if ((ki.rcvid && copied && rt_copy_to_user(buf, request, copied)) ||
        rt_copy_to_user(uinfo, &ki, sizeof(ki))) {
        if (ki.rcvid)
            rt_msg_reply(chid, ki.rcvid, NULL, 0, -ES_EFAULT);
        return -ES_EFAULT;
    }
    return 0;
}

long sys_msg_reply(u64 *frame)
{
    const void *rbuf = (const void *)FR(2);
    u32 rlen = (u32)FR(3);
    char reply[RT_MSG_BYTES];

    if (rlen > sizeof(reply))
        return -ES_EINVAL;
    if (rlen && (!sys_access_ok(rbuf, rlen) || rt_copy_from_user(reply, rbuf, rlen)))
        return -ES_EFAULT;
    return rt_msg_reply(user_channel(FR(0)), FR(1), reply, rlen, (long)FR(4));
}

long sys_msg_pulse(u64 *frame)
{
    return rt_msg_pulse((int)FR(0), (s64)FR(1), FR(2));
}

static long mq_by_name(u64 addr, bool unlink)
{
    char name[RT_MQ_NAME];
    int err;

    if (!rt_cur->proc || !(rt_cur->proc->caps & CAP_MM))
        return -ES_EPERM;
    err = sys_copy_in_str_strict(name, addr, sizeof(name));
    if (err)
        return err;
    if (!name[0])
        return -ES_EINVAL;
    return unlink ? rt_mq_unlink(name) : rt_mq_open(name);
}

long sys_mq_open(u64 *frame)
{
    return mq_by_name(FR(0), false);
}

long sys_mq_send(u64 *frame)
{
    return rt_mq_send((long)FR(0), FR(1), (u32)FR(2));
}

long sys_mq_receive(u64 *frame)
{
    void *uval = (void *)FR(0);

    if (!sys_access_ok(uval, sizeof(u64)))
        return -ES_EFAULT;
    return rt_mq_receive_user((long)FR(1), uval, FR(2));
}

long sys_mq_close(u64 *frame)
{
    return rt_mq_close((long)FR(0));
}

long sys_mq_unlink(u64 *frame)
{
    return mq_by_name(FR(0), true);
}

long sys_msg_read(u64 *frame)
{
    void *dst = (void *)FR(3);
    u32 len = (u32)FR(4);
    char data[RT_MSG_LONG];
    long r;

    if (!sys_access_ok(dst, len))
        return -ES_EFAULT;
    r = rt_msg_read(user_channel(FR(0)), FR(1), FR(2), data, len);
    if (r > 0 && rt_copy_to_user(dst, data, (u64)r))
        return -ES_EFAULT;
    return r;
}

long sys_pipe(u64 *frame)
{
    long r;

    (void)frame;
    if (!rt_cur->proc)
        return -ES_EINVAL;
    if (!(rt_cur->proc->caps & CAP_MM))
        return -1;
    r = rt_pipe_create(rt_cur->proc);
    if (r < 0)
        return r;
    return r;
}

long sys_pipe2(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    u32 flags = (u32)FR(1);
    int fds[2];
    long r;

    if (!p)
        return -ES_EINVAL;
    if (!(p->caps & CAP_MM))
        return -ES_EPERM;
    if (flags & ~(ES_O_CLOEXEC | 0x800u))
        return -ES_EINVAL;
    if (!sys_access_ok((void *)FR(0), sizeof(fds)))
        return -ES_EFAULT;
    r = rt_pipe_create(p);
    if (r < 0)
        return r;
    fds[0] = (int)(r & 0xFFFFu);
    fds[1] = (int)(((u64)r >> 16) & 0xFFFFu);
    if (flags & ES_O_CLOEXEC) {
        rt_fd_cloexec(p, fds[0], ES_F_SETFD, FD_CLOEXEC);
        rt_fd_cloexec(p, fds[1], ES_F_SETFD, FD_CLOEXEC);
    }
    if (rt_copy_to_user((void *)FR(0), fds, sizeof(fds))) {
        rt_fd_close(p, fds[0]);
        rt_fd_close(p, fds[1]);
        return -ES_EFAULT;
    }
    return 0;
}

long sys_futex(u64 *frame)
{
    u64 uaddr = FR(0);
    u32 op = (u32)FR(1) & ~RT_FUTEX_PRIVATE_FLAG;
    u64 val = FR(2);
    u64 tmo = FR(3);
    u64 uaddr2 = FR(4);
    u64 arg3 = RT_WAIT_FOREVER;

    /* A null FUTEX_WAIT / FUTEX_LOCK_PI timeout means wait indefinitely. */
    if (!rt_cur->proc)
        return -ES_EINVAL;
    if (op == RT_FUTEX_WAIT_BITSET)
        op = RT_FUTEX_WAIT;
    if (op != RT_FUTEX_WAIT && op != RT_FUTEX_WAKE &&
        op != RT_FUTEX_REQUEUE && op != RT_FUTEX_LOCK_PI &&
        op != RT_FUTEX_UNLOCK_PI)
        return -ES_ENOSYS;
    if (uaddr & (sizeof(u32) - 1))
        return -ES_EINVAL;
    if (!sys_access_ok((const void *)uaddr, sizeof(u32)))
        return -ES_EFAULT;
    if (op == RT_FUTEX_WAIT || op == RT_FUTEX_LOCK_PI) {
        if (tmo) {
            u64 ts[2];

            if (sys_copy_from_user_checked(ts, (const void *)tmo, sizeof(ts)))
                return -ES_EFAULT;
            if (sys_ts_to_ticks_ceil(ts, &arg3))
                return -ES_EINVAL;
            if (!arg3)
                return -ES_ETIMEDOUT;
        }
    } else if (op == RT_FUTEX_REQUEUE) {
        u32 probe1, probe2;

        if ((long)val < 0 || (long)tmo < 0)
            return -ES_EINVAL;
        if (uaddr2 & (sizeof(u32) - 1))
            return -ES_EINVAL;
        if (!sys_access_ok((const void *)uaddr2, sizeof(u32)))
            return -ES_EFAULT;
        if (rt_get_user_u32(&probe1, (const void *)uaddr) ||
            rt_get_user_u32(&probe2, (const void *)uaddr2))
            return -ES_EFAULT;
        arg3 = tmo;
    }
    return rt_futex(rt_cur->proc, uaddr, op, (u32)val, arg3, uaddr2);
}
