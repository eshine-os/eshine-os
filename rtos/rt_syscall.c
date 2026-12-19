/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "miniuart.h"
#include "hvc.h"
#include "kernel/include/version.h"

/* The saved x0 occupies a padded slot. See the frame layout in vec.S. */
#define FR(i) (*(u64 *)((char *)frame + ((i) == 0 ? 16 : 24 + 8 * (i))))

#define ES_EFAULT 14

#define ES_PROT_READ  1u
#define ES_PROT_WRITE 2u
#define ES_PROT_EXEC  4u
#define ES_NR_MPROTECT 226u
#define RT_U_SECPROBE 0x186u

extern int rt_load_user_u32(u32 *dst, const void *src);
extern int rt_store_user_u32(void *dst, u32 val);
extern int rt_load_user_u64(u64 *dst, const void *src);
extern u64 rt_as_mmap_prot(struct rt_proc *p, u64 hint, u64 len, u32 prot);
extern int rt_as_mprotect(struct rt_proc *p, u64 start, u64 len, u32 prot);
extern int rt_as_secprobe(struct rt_proc *p, u64 va, u32 prot);

static int access_ok(const void *p, u64 len)
{
    static const u64 starts[] = {0x40200000UL, 0x40C00000UL, 0x41000000UL};
    u64 a = (u64)p;

    for (u32 i = 0; i < sizeof(starts) / sizeof(starts[0]); i++) {
        u64 end = starts[i] + 0x200000UL;

        if (a >= starts[i] && a < end && len <= end - a)
            return 1;
    }
    return 0;
}

static int copy_from_user_checked(void *dst, const void *src, u64 len)
{
    if (!access_ok(src, len))
        return -ES_EFAULT;
    return rt_copy_from_user(dst, src, len);
}

static int copy_to_user_checked(void *dst, const void *src, u64 len)
{
    if (!access_ok(dst, len))
        return -ES_EFAULT;
    return rt_copy_to_user(dst, src, len);
}

int rt_get_user_u32(u32 *dst, const void *src)
{
    if (((u64)src & (sizeof(*dst) - 1)) || !access_ok(src, sizeof(*dst)))
        return -ES_EFAULT;
    return rt_load_user_u32(dst, src);
}

int rt_put_user_u32(void *dst, u32 val)
{
    if (((u64)dst & (sizeof(val) - 1)) || !access_ok(dst, sizeof(val)))
        return -ES_EFAULT;
    return rt_store_user_u32(dst, val);
}

static long sys_read(u64 *frame)
{
    char *ub = (char *)FR(1);
    u64 len = FR(2);
    struct rt_open_file *file;
    bool console;
    long c;

    if (!len)
        return 0;
    file = rt_fd_get_stdio(rt_cur->proc, (int)FR(0), &console);
    if (!file && !console)
        return -ES_EBADF;
    if (!console) {
        char kbuf[64];
        long r;

        if (len > sizeof(kbuf))
            len = sizeof(kbuf);
        r = access_ok(ub, len) ? rt_fd_read_file(file, kbuf, (u32)len)
                               : -ES_EFAULT;
        rt_fd_put(file);
        if (r > 0 && rt_copy_to_user(ub, kbuf, (u64)r))
            return -ES_EFAULT;
        return r;
    }
    if (!access_ok(ub, 1)) {
        if (file)
            rt_fd_put(file);
        return -ES_EFAULT;
    }
    for (;;) {
        c = rt_getc_nb();
        if (c >= 0)
            break;
        rt_block_rx();
    }
    if (file)
        rt_fd_put(file);
    if (c == 0x04)
        return 0;
    char byte = (char)c;

    return rt_copy_to_user(ub, &byte, 1) ? -ES_EFAULT : 1;
}

static long sys_write(u64 *frame)
{
    const char *ub = (const char *)FR(1);
    u64 len = FR(2);
    char kbuf[256];
    struct rt_open_file *file;
    bool console;
    long status;

    if (len > sizeof(kbuf))
        len = sizeof(kbuf);
    if (len && (!access_ok(ub, len) || rt_copy_from_user(kbuf, ub, len)))
        return -ES_EFAULT;
    file = rt_fd_get_stdio(rt_cur->proc, (int)FR(0), &console);
    if (!file && !console)
        return -ES_EBADF;
    if (console) {
        rt_puts_n(kbuf, (u32)len);
        status = len;
    } else {
        status = rt_fd_write_file(file, kbuf, (u32)len);
    }
    if (file)
        rt_fd_put(file);
    return status;
}

static long sys_getpid(u64 *frame)
{
    (void)frame;
    return (long)rt_pid_of(rt_cur);
}

static long sys_sysinfo(u64 *frame)
{
    struct rt_sysinfo *ub = (struct rt_sysinfo *)FR(0);
    u64 len = FR(1);
    struct rt_sysinfo si;
    u32 i;

    if (len < sizeof(si))
        return -ES_EINVAL;
    if (!access_ok(ub, sizeof(si)))
        return -ES_EFAULT;
    for (i = 0; i + 1 < sizeof(si.ver) && ESHINE_VERSION_STR[i]; i++)
        si.ver[i] = ESHINE_VERSION_STR[i];
    for (; i < sizeof(si.ver); i++)
        si.ver[i] = '\0';
    si.tick = rt_ticks;
    si.el0 = 1;
    si.rsv = 0;
    return rt_copy_to_user(ub, &si, sizeof(si));
}

#define ES_EAGAIN 11
#define ES_ENOMEM 12

static struct rt_ptimer ptimer_pool[8];
/* Serialize syscall-side slot selection, publication, and retirement. */
static unsigned long ptimer_slots_lock;
/* Serialize wait registration with zombie publication and reaping. */
static unsigned long proc_wait_lock;
/* PIDs are one-based slot numbers and may be recycled during copyout. */
static u64 reap_generation[RT_PROC_MAX];
/* Protected by ptimer_slots_lock. Detect replacement or rearming during copyout. */
static u64 timer_generation[8];
static u64 timer_retired[8];

int rt_ptimer_in_pool(void *tm)
{
    u64 v = (u64)tm;

    return v >= (u64)ptimer_pool &&
           v < (u64)(ptimer_pool + 8) &&
           (v - (u64)ptimer_pool) % sizeof(struct rt_ptimer) == 0;
}

static void ptimer_fire(void *arg)
{
    struct rt_ptimer *pt = arg;
    struct rt_proc *p = pt->owner;
    rt_task_t *t;
    unsigned int idx;

    if (!p || !p->used || p->state == RT_PROC_EXITING ||
        p->state == RT_PROC_ZOMBIE) {
        rt_timer_stop(&pt->tm);
        return;
    }
    if (pt->target_tid) {
        for (t = rt_ps_first(&idx); t; t = rt_ps_next(&idx))
            if (t->state != RT_FREE && t->state != RT_DEAD &&
                t->state != RT_CREATING && t->tid && t->tid == pt->target_tid)
                break;
    } else {
        t = p->leader;
    }
    if (!t)
        return;
    if (t->sig_pending & (1u << pt->signo)) {
        pt->overrun++;
        return;
    }
    rt_sig_queueinfo_ctx((long)(pt->target_tid ? pt->target_tid : t->tid),
                         (u32)pt->signo, pt->value);
}

static void ptimer_exit_all(struct rt_proc *p)
{
    u64 d = rt_spin_lock(&ptimer_slots_lock);
    u32 i;

    for (i = 0; i < 8; i++)
        if (ptimer_pool[i].owner == p) {
            rt_timer_stop(&ptimer_pool[i].tm);
            ptimer_pool[i].owner = NULL;
            timer_generation[i]++;
            timer_retired[i]++;
        }
    rt_spin_unlock(&ptimer_slots_lock, d);
}

/*
 * Fetch the next link before waking a waiter. The walk is best effort because
 * the registered list is in the exiting process's address space.
 */
void rt_robust_exit_walk(struct rt_proc *p, rt_task_t *t)
{
    u64 node;
    u32 guard = 0;

    if (!p || !t)
        return;
    node = t->robust_head;
    t->robust_head = 0;
    t->robust_len = 0;
    while (node && guard++ < 100) {
        u64 next;

        if ((node & (sizeof(next) - 1)) ||
            !access_ok((const void *)node, sizeof(next)) ||
            rt_load_user_u64(&next, (const void *)node))
            break;
        rt_futex_wake_key(p, node, 1);
        node = next;
    }
}

static long sys_exit(u64 *frame)
{
    long code = (long)FR(0);
    struct rt_proc *p = rt_cur->proc;

    rt_msg_abandon_task(rt_cur);
    rt_fd_abandon_task(rt_cur);
    if (p) {
        u64 d;

        if (p->leader != rt_cur) {
            rt_thr_exit();
            __builtin_unreachable();
        }
        rt_robust_exit_walk(p, rt_cur);
        /* cancel task pins before dropping the table */
        rt_thr_group_kill(p);
        ptimer_exit_all(p);
        rt_fd_close_all(p);
        rt_proc_exit(p, (int)code);

        d = rt_spin_lock(&proc_wait_lock);

        p->state = RT_PROC_ZOMBIE;
        rt_task_wake_all(RT_PROC_BIT);
        rt_spin_unlock(&proc_wait_lock, d);
    }
    rt_task_exit();
    __builtin_unreachable();
}

static int mmap_prot_ok(u64 prot)
{
    const u64 wx = ES_PROT_WRITE | ES_PROT_EXEC;

    return prot <= (ES_PROT_READ | wx) && (prot & wx) != wx;
}

static long sys_mmap(u64 *frame)
{
    u64 hint = FR(0);
    u64 len = FR(1);
    u64 prot = FR(2);
    u64 va;

    if (!rt_cur->proc || !len || !mmap_prot_ok(prot))
        return -ES_EINVAL;
    if (!(rt_cur->proc->caps & CAP_MM))
        return -1;
    va = rt_as_mmap_prot(rt_cur->proc, hint, len, (u32)prot);
    return va ? (long)va : -ES_ENOMEM;
}

static long sys_mprotect(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    u64 prot = FR(2);

    if (!p || !mmap_prot_ok(prot))
        return -ES_EINVAL;
    if (!(p->caps & CAP_MM))
        return -1;
    if (!FR(1))
        return 0;
    if (rt_as_mprotect(p, FR(0), FR(1), (u32)prot) < 0)
        return -ES_EINVAL;
    return 0;
}

static long sys_munmap(u64 *frame)
{
    if (!rt_cur->proc ||
        rt_as_munmap(rt_cur->proc, FR(0), FR(1)) < 0)
        return -ES_EINVAL;
    return 0;
}

static long sys_wait4(u64 *frame)
{
    struct rt_proc *parent = rt_cur->proc;
    long pid = (long)FR(0);
    void *ust = (void *)FR(1);
    bool nohang = FR(2) & 1u;

    if (!parent || pid <= 0)
        return -ES_EINVAL;
    for (;;) {
        u64 d = rt_spin_lock(&proc_wait_lock);
        int code;
        struct rt_proc *z = rt_proc_zombie_find((int)pid, &code);

        if (z) {
            u64 status = (u32)code;
            u32 slot = (u32)z->pid - 1;

            if (ust) {
                u64 generation = reap_generation[slot];

                rt_spin_unlock(&proc_wait_lock, d);
                if (copy_to_user_checked(ust, &status, sizeof(status)))
                    return -ES_EFAULT;
                d = rt_spin_lock(&proc_wait_lock);
                if (generation != reap_generation[slot]) {
                    rt_spin_unlock(&proc_wait_lock, d);
                    return -10; /* Another waiter reaped this child. */
                }
            }
            reap_generation[slot]++;
            rt_proc_reap(z);
            rt_spin_unlock(&proc_wait_lock, d);
            return pid;
        }
        if (rt_proc_child_alive(parent, (int)pid) <= 0) {
            rt_spin_unlock(&proc_wait_lock, d);
            return -10;
        }
        if (nohang) {
            rt_spin_unlock(&proc_wait_lock, d);
            return 0;
        }
        rt_cur->wait_mask = RT_PROC_BIT;
        rt_rdy_leave(rt_cur, RT_BLOCK);
        rt_spin_unlock(&proc_wait_lock, d);
        rt_sched();
    }
}

static long sys_fork(u64 *frame)
{
    struct rt_proc *pp = rt_cur->proc, *cp;
    rt_task_t *ct;

    if (!pp)
        return -ES_EINVAL;
    if (!(pp->caps & CAP_SPAWN))
        return -1;
    if (rt_proc_child_count(pp) >= pp->max_child)
        return -ES_EAGAIN;
    if (rt_proc_create(NULL, &cp) < 0)
        return -ES_EAGAIN;
    if (rt_proc_fork_as(pp, cp) < 0) {
        rt_proc_reap(cp);
        return -ES_ENOMEM;
    }
    cp->state = RT_PROC_RUN;
    cp->parent = pp->pid;
    rt_fd_fork(pp, cp);
    rt_sig_fork(pp, cp);
    ct = rt_task_prepare_el0("child", NULL, NULL, rt_cur->prio + 1,
                             (void *)rt_cur->usp);
    if (!ct) {
        rt_fd_close_all(cp);
        rt_proc_reap(cp);
        return -ES_EAGAIN;
    }
    {
        u64 *dst = (u64 *)(void *)ct->sp;
        u32 i;

        for (i = 0; i < 272 / 8; i++)
            dst[i] = frame[i];
        dst[2] = RT_FORK_MAGIC;
    }
    rt_fp_fork_copy(ct, rt_cur);
    ct->usp = rt_cur->usp;
    ct->tpidr_el0 = rt_cur->tpidr_el0;
    ct->proc = cp;
    ct->ttbr = rt_proc_ttbr(cp);
    ct->tid = (u64)cp->pid;
    cp->leader = ct;
    rt_ready_push(ct);
    return (long)cp->pid;
}

static long sys_exec_setup(u64 *frame)
{
    if (rt_cur->proc) {
        rt_proc_t *p = rt_cur->proc;
        rt_fd_close_exec(p);
        p->brk = p->mmap_next;
        rt_cur->robust_head = 0;
        rt_cur->robust_len = 0;
    }
    return sys_exec_setup_impl(frame, FR(0), FR(1), FR(2), 0, 0, 0);
}

#define ES_EEXIST 17
#define ES_ESRCH   3

static int copy_in_str(char *dst, u64 uptr, u32 max)
{
    u32 i;

    for (i = 0; i + 1 < max; i++) {
        if (copy_from_user_checked(&dst[i], (const void *)(uptr + i), 1))
            return -ES_EFAULT;
        if (!dst[i])
            return 0;
    }
    dst[i] = '\0';
    return 0;
}

static void kpath_norm(char *p)
{
    char tmp[48];
    char *s = p;
    u32 n, i;

    while (s[0] == '.' && (s[1] == '/' ||
                          (s[1] == '.' && s[2] == '/')))
        s += (s[1] == '.') ? 3 : 2;
    if (!s[0])
        return;
    if (s[0] == '.' && (!s[1] || (s[1] == '.' && !s[2]))) {
        p[0] = '/';
        p[1] = '\0';
        return;
    }
    if (s[0] == '/') {
        if (s != p) {
            for (n = 0; s[n]; n++)
                p[n] = s[n];
            p[n] = '\0';
        }
        return;
    }
    for (n = 0; s[n] && n + 1 < sizeof(tmp); n++)
        ;
    tmp[0] = '/';
    for (i = 0; i < n; i++)
        tmp[1 + i] = s[i];
    tmp[1 + n] = '\0';
    for (i = 0; i <= n + 1; i++)
        p[i] = tmp[i];
}

static long sys_ch_create(u64 *frame)
{
    return rt_msg_ch_create((u32)FR(0));
}

static long sys_ch_destroy(u64 *frame)
{
    return rt_msg_ch_destroy((int)FR(0));
}

static long sys_name_attach(u64 *frame)
{
    char kpath[48];

    if (copy_in_str(kpath, FR(0), sizeof(kpath)) < 0)
        return -ES_EFAULT;
    return rt_msg_name_attach(kpath, (int)FR(1));
}

static long sys_name_detach(u64 *frame)
{
    char kpath[48];

    if (copy_in_str(kpath, FR(0), sizeof(kpath)) < 0)
        return -ES_EFAULT;
    return rt_msg_name_detach(kpath);
}

static long sys_name_open(u64 *frame)
{
    char kpath[48];

    if (copy_in_str(kpath, FR(0), sizeof(kpath)) < 0)
        return -ES_EFAULT;
    return rt_msg_name_open(kpath);
}

static long sys_conn_detach(u64 *frame)
{
    return rt_msg_conn_detach((int)FR(0));
}

/*
 * IPC holds its queue lock while moving kernel buffers. User copies occur
 * outside the lock and can fail through the uaccess fixups.
 */
static long sys_msg_send(u64 *frame)
{
    const void *sbuf = (const void *)FR(1);
    void *rbuf = (void *)FR(3);
    u32 slen = (u32)FR(2), rlen = (u32)FR(4), copied = 0;
    char request[RT_MSG_LONG], reply[RT_MSG_BYTES];
    long r;

    if (slen > sizeof(request) || rlen > sizeof(reply))
        return -ES_EINVAL;
    if ((slen && (!access_ok(sbuf, slen) || rt_copy_from_user(request, sbuf, slen))) ||
        (rlen && !access_ok(rbuf, rlen)))
        return -ES_EFAULT;
    r = rt_msg_send_user((int)FR(0), request, slen, reply, rlen, FR(5), &copied);
    if (copied && rt_copy_to_user(rbuf, reply, copied))
        return -ES_EFAULT;
    return r;
}

static long sys_msg_recv(u64 *frame)
{
    int chid = (int)FR(0);
    void *buf = (void *)FR(1);
    u32 buflen = (u32)FR(2), copied;
    struct rt_recvinfo ki, *uinfo = (struct rt_recvinfo *)FR(4);
    char request[RT_MSG_LONG];
    long r;

    if ((buflen && !access_ok(buf, buflen)) || !access_ok(uinfo, sizeof(ki)))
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

static long sys_msg_reply(u64 *frame)
{
    const void *rbuf = (const void *)FR(2);
    u32 rlen = (u32)FR(3);
    char reply[RT_MSG_BYTES];

    if (rlen > sizeof(reply))
        return -ES_EINVAL;
    if (rlen && (!access_ok(rbuf, rlen) || rt_copy_from_user(reply, rbuf, rlen)))
        return -ES_EFAULT;
    return rt_msg_reply((int)FR(0), FR(1), reply, rlen, (long)FR(4));
}

static long sys_msg_pulse(u64 *frame)
{
    return rt_msg_pulse((int)FR(0), (s64)FR(1), FR(2));
}

static long sys_fdopen(u64 *frame)
{
    char kpath[48];
    struct rt_proc *p = rt_cur->proc;

    if (!p)
        return -ES_EINVAL;
    if (copy_in_str(kpath, FR(0), sizeof(kpath)) < 0)
        return -ES_EFAULT;
    kpath_norm(kpath);
    return rt_fd_open(p, kpath);
}

static long sys_shm_create(u64 *frame)
{
    if (!rt_cur->proc)
        return -ES_EINVAL;
    if (!(rt_cur->proc->caps & CAP_MM))
        return -1;
    return rt_shm_create((u32)FR(0));
}

static long sys_shm_attach(u64 *frame)
{
    if (!rt_cur->proc)
        return -ES_EINVAL;
    return rt_shm_attach(rt_cur->proc, (long)FR(0), FR(1));
}

static long sys_shm_detach(u64 *frame)
{
    if (!rt_cur->proc)
        return -ES_EINVAL;
    return rt_shm_detach(rt_cur->proc, (long)FR(0));
}

static long sys_shm_destroy(u64 *frame)
{
    return rt_shm_destroy((long)FR(0));
}

static long sys_fdcreate(u64 *frame)
{
    char kpath[48];

    if (!rt_cur->proc)
        return -ES_EINVAL;
    if (copy_in_str(kpath, FR(0), sizeof(kpath)) < 0)
        return -ES_EFAULT;
    kpath_norm(kpath);
    return rt_fd_create(rt_cur->proc, kpath);
}

static long sys_fdunlink(u64 *frame)
{
    char kpath[48];

    if (!rt_cur->proc)
        return -ES_EINVAL;
    if (copy_in_str(kpath, FR(0), sizeof(kpath)) < 0)
        return -ES_EFAULT;
    kpath_norm(kpath);
    return rt_fd_unlink(rt_cur->proc, kpath);
}

static long sys_fddir(u64 *frame)
{
    char kpath[48];
    char *ub = (char *)FR(2);
    u32 ulen = (u32)FR(3);
    u32 n, z;
    long r;

    if (!rt_cur->proc || !ulen)
        return -ES_EINVAL;
    n = ulen < sizeof(kpath) ? ulen : (u32)sizeof(kpath);
    if (!access_ok(ub, n))
        return -ES_EFAULT;
    for (z = 0; z < sizeof(kpath); z++)
        kpath[z] = 0;
    r = rt_fd_dir(rt_cur->proc, (int)FR(0), kpath, sizeof(kpath));
    kpath[n - 1] = '\0';
    if (rt_copy_to_user(ub, kpath, n))
        return -ES_EFAULT;
    return r;
}

static long sys_mq_open(u64 *frame)
{
    char kpath[32];

    if (!rt_cur->proc)
        return -ES_EINVAL;
    if (!(rt_cur->proc->caps & CAP_MM))
        return -1;
    if (copy_in_str(kpath, FR(0), sizeof(kpath)) < 0)
        return -ES_EFAULT;
    return rt_mq_open(kpath);
}

static long sys_mq_send(u64 *frame)
{
    return rt_mq_send((long)FR(0), FR(1), (u32)FR(2));
}

static long sys_mq_receive(u64 *frame)
{
    void *uval = (void *)FR(0);

    if (!access_ok(uval, sizeof(u64)))
        return -ES_EFAULT;
    return rt_mq_receive_user((long)FR(1), uval, FR(2));
}

static long sys_mq_close(u64 *frame)
{
    return rt_mq_close((long)FR(0));
}

static long sys_mq_unlink(u64 *frame)
{
    char kpath[32];

    if (copy_in_str(kpath, FR(0), sizeof(kpath)) < 0)
        return -ES_EFAULT;
    return rt_mq_unlink(kpath);
}

static long sys_msg_read(u64 *frame)
{
    void *dst = (void *)FR(3);
    u32 len = (u32)FR(4);
    char data[RT_MSG_LONG];
    long r;

    if (!access_ok(dst, len))
        return -ES_EFAULT;
    r = rt_msg_read((int)FR(0), FR(1), FR(2), data, len);
    if (r > 0 && rt_copy_to_user(dst, data, (u64)r))
        return -ES_EFAULT;
    return r;
}

static long sys_pipe(u64 *frame)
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

static long sys_fdclose(u64 *frame)
{
    if (!rt_cur->proc)
        return -ES_EINVAL;
    return rt_fd_close(rt_cur->proc, (int)FR(0));
}

static long sys_fdread(u64 *frame)
{
    char *ub = (char *)FR(1);
    u32 len = (u32)FR(2);
    char kbuf[64];
    long r;

    if (!rt_cur->proc)
        return -ES_EINVAL;
    if (len > sizeof(kbuf))
        len = sizeof(kbuf);
    if (len && !access_ok(ub, len))
        return -ES_EFAULT;
    r = rt_fd_read(rt_cur->proc, (int)FR(0), kbuf, len);
    if (r > 0 && rt_copy_to_user(ub, kbuf, (u64)r))
        return -ES_EFAULT;
    return r;
}

static long sys_fdwrite(u64 *frame)
{
    const char *ub = (const char *)FR(1);
    u32 len = (u32)FR(2);
    char kbuf[44];

    if (!rt_cur->proc)
        return -ES_EINVAL;
    if (len > sizeof(kbuf))
        len = sizeof(kbuf);
    if (len && (!access_ok(ub, len) || rt_copy_from_user(kbuf, ub, len)))
        return -ES_EFAULT;
    return rt_fd_write(rt_cur->proc, (int)FR(0), kbuf, len);
}

static long sys_futex(u64 *frame)
{
    u64 uaddr = FR(0);
    u32 op = (u32)FR(1) & ~RT_FUTEX_PRIVATE_FLAG;
    u64 tmo = FR(3);
    u64 ticks = RT_WAIT_FOREVER;

    /* A null FUTEX_WAIT timeout means wait indefinitely. */
    if (!rt_cur->proc)
        return -ES_EINVAL;
    if (op == RT_FUTEX_WAIT_BITSET)
        op = RT_FUTEX_WAIT;
    if (op == RT_FUTEX_WAIT) {
        if (uaddr & (sizeof(u32) - 1))
            return -ES_EINVAL;
        if (!access_ok((const void *)uaddr, sizeof(u32)))
            return -ES_EFAULT;
        if (tmo) {
            u64 ts[2];

            if (copy_from_user_checked(ts, (const void *)tmo, sizeof(ts)))
                return -ES_EFAULT;
            ticks = ts[0] * RT_HZ + ts[1] / (1000000000ULL / RT_HZ);
            if (!ticks)
                return -110;
        }
    }
    return rt_futex(rt_cur->proc, uaddr, op, (u32)FR(2), ticks);
}

static long sys_kill(u64 *frame)
{
    if (rt_cur->proc && !(rt_cur->proc->caps & CAP_KILL))
        return -1;
    return rt_sig_kill((int)FR(0), (u32)FR(1));
}

static long sys_sigaction(u64 *frame)
{
    if (!rt_cur->proc)
        return -ES_EINVAL;
    return rt_sig_action(rt_cur->proc, (u32)FR(0), FR(1), FR(2));
}

static long sys_sigqueueinfo(u64 *frame)
{
    if (rt_cur->proc && !(rt_cur->proc->caps & CAP_KILL))
        return -1;
    return rt_sig_queueinfo((long)FR(0), (u32)FR(1), FR(2));
}

static long sys_sigtimedwait(u64 *frame)
{
    if (!rt_cur->proc)
        return -ES_EINVAL;
    return rt_sig_timedwait((u32)FR(0), FR(1));
}

static long sys_rt_sigreturn(u64 *frame)
{
    return rt_sig_return(frame);
}

static long sys_readv(u64 *frame)
{
    const void *uiov = (const void *)FR(1);
    u64 iov[16];
    u64 cnt = FR(2);
    long total = 0;
    u32 i;

    if (!rt_cur->proc)
        return -ES_EINVAL;
    if (cnt > 8)
        return -ES_EINVAL;
    if (cnt && (!access_ok(uiov, cnt * 16) ||
                rt_copy_from_user(iov, uiov, cnt * 16)))
        return -ES_EFAULT;
    for (i = 0; i < (u32)cnt; i++) {
        char *ub = (char *)iov[i * 2];
        u64 len = iov[i * 2 + 1];
        char kbuf[64];

        if (len == 0UL)
            continue;
        if (!access_ok(ub, len))
            return -ES_EFAULT;
        for (u64 off = 0; off < len; off += sizeof(kbuf)) {
            u64 m = len - off > sizeof(kbuf) ? sizeof(kbuf) : len - off;
            long r = rt_fd_read(rt_cur->proc, (int)FR(0), kbuf, (u32)m);

            if (r < 0)
                return total > 0 ? total : r;
            if (r == 0)
                return total;
            if (rt_copy_to_user(ub + off, kbuf, (u64)r))
                return total > 0 ? total : -ES_EFAULT;
            total += r;
            if ((u64)r < m)
                return total;
        }
    }
    return total;
}

static long sys_writev(u64 *frame)
{
    const void *uiov = (const void *)FR(1);
    u64 iov[16];
    u64 cnt = FR(2);
    struct rt_open_file *file;
    bool console;
    long total = 0;
    u32 i;

    if (cnt > 8)
        return -ES_EINVAL;
    if (cnt && (!access_ok(uiov, cnt * 16) ||
                rt_copy_from_user(iov, uiov, cnt * 16)))
        return -ES_EFAULT;
    file = rt_fd_get_stdio(rt_cur->proc, (int)FR(0), &console);
    if (!file && !console)
        return -ES_EBADF;
    for (i = 0; i < (u32)cnt; i++) {
        const char *ub = (const char *)iov[i * 2];
        u64 len = iov[i * 2 + 1];
        u64 off = 0;

        if (len > 65536UL) {
            static int said;

            if (!said) {
                said = 1;
                rt_puts("wvtrip: huge iov\n");
                rt_puts_hex("  fd ", (u64)FR(0), "");
                rt_puts_hex(" base 0x", (u64)ub, "");
                rt_puts_hex(" len 0x", len, "\n");
                rt_puts("  task ");
                rt_puts(rt_cur->name);
                rt_puts_hex(" pid ", (u64)rt_cur->tid, "\n");
            }
        }
        while (off < len) {
            char kbuf[256];
            u64 m = len - off;
            u64 budget = 4096UL - (u64)total;

            if (!budget)
                goto out;
            if (m > sizeof(kbuf))
                m = sizeof(kbuf);
            if (m > budget)
                m = budget;
            if (!access_ok(ub + off, m) ||
                rt_copy_from_user(kbuf, ub + off, m)) {
                if (file)
                    rt_fd_put(file);
                return total > 0 ? total : -ES_EFAULT;
            }
            if (m >= 32) {
                static u32 sp_hits;
                u32 sp_all = 1;

                for (u64 k = 0; k < m; k++)
                    if (kbuf[k] != 0x20) {
                        sp_all = 0;
                        break;
                    }
                if (sp_all && sp_hits < 6) {
                    sp_hits++;
                    rt_puts("wvtrip: all-space chunk\n");
                    rt_puts_hex("  hit ", (u64)sp_hits, "");
                    rt_puts_hex(" fd ", (u64)FR(0), "");
                    rt_puts_hex(" iov ", (u64)i, "/");
                    rt_puts_hex("", cnt, "");
                    rt_puts_hex(" base 0x", (u64)(ub + off), "");
                    rt_puts_hex(" len 0x", m, "\n");
                    rt_puts_hex("  lr 0x", FR(30), "");
                    rt_puts_hex(" elr 0x", ((u64 *)frame)[0], "\n");
                    rt_puts("  task ");
                    rt_puts(rt_cur->name);
                    rt_puts_hex(" pid ", (u64)rt_cur->tid, "\n");
                }
            }
            if (!console) {
                long r = rt_fd_write_file(file, kbuf, (u32)m);

                if (r < 0) {
                    if (file)
                        rt_fd_put(file);
                    return total > 0 ? total : r;
                }
                total += r;
                off += (u64)r;
                if ((u64)r < m)
                    goto out;
            } else {
                rt_puts_n(kbuf, (u32)m);
                total += (long)m;
                off += m;
            }
        }
    }
out:
    if (file)
        rt_fd_put(file);
    return total;
}

static long sys_ioctl(u64 *frame)
{
    (void)frame;
    return -25;
}

static long sys_set_tid_address(u64 *frame)
{
    rt_cur->ctid = FR(0);
    return (long)rt_cur->tid;
}

static long sys_rt_sigprocmask(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    u32 how = (u32)FR(0);
    const void *uset = (const void *)FR(1);
    void *uold = (void *)FR(2);
    u64 set, old;                 /* 8-byte user ABI, 32-bit signal mask */

    if (!p || (uset && how > 2))
        return -ES_EINVAL;
    if (uset && copy_from_user_checked(&set, uset, sizeof(set)))
        return -ES_EFAULT;
    old = p->sig_blocked;
    if (uold && copy_to_user_checked(uold, &old, sizeof(old)))
        return -ES_EFAULT;
    if (uset) {
        if (how == 0)
            p->sig_blocked |= (u32)set;
        else if (how == 1)
            p->sig_blocked &= ~(u32)set;
        else
            p->sig_blocked = (u32)set;
    }
    return 0;
}

static long sys_lseek(u64 *frame)
{
    if (!rt_cur->proc)
        return -ES_EINVAL;
    if (FR(1) > 0xFFFFFFFFULL)
        return -ES_EINVAL;
    return rt_fd_seek_whence(rt_cur->proc, (int)FR(0), FR(1), (u32)FR(2));
}

static long sys_clone(u64 *frame)
{
    u32 flags = (u32)FR(0);
    u64 stack = FR(1), ptid = FR(2), tls = FR(3), ctid = FR(4);

    if (!rt_cur->proc)
        return -ES_EINVAL;
    if (!(rt_cur->proc->caps & CAP_SPAWN))
        return -1;
    if ((flags & RT_CLONE_PARENT_SETTID) && ptid &&
        !access_ok((void *)ptid, sizeof(u32)))
        return -ES_EFAULT;
    if ((flags & RT_CLONE_CHILD_CLEARTID) && ctid &&
        !access_ok((void *)ctid, sizeof(u32)))
        return -ES_EFAULT;
    if ((flags & RT_CLONE_SETTLS) && tls &&
        tls < 0x40200000UL)
        return -ES_EINVAL;
    /* AArch64 musl implements fork with clone(SIGCHLD, 0). */
    if (!(flags & RT_CLONE_THREAD) &&
        !(flags & ~(RT_CLONE_VM | RT_CLONE_VFORK | 0xFFu)))
        return sys_fork(frame);
    return sys_clone_impl(frame, flags, stack, ptid, tls, ctid);
}

static long sys_gettid(u64 *frame)
{
    (void)frame;
    return (long)rt_cur->tid;
}

static long sys_cap_drop(u64 *frame)
{
    u64 mask = FR(0);

    if (!rt_cur->proc)
        return -ES_EINVAL;
    rt_cur->proc->caps &= ~mask;
    return 0;
}

static long sys_cap_get(u64 *frame)
{
    (void)frame;
    if (!rt_cur->proc)
        return -ES_EINVAL;
    return (long)rt_cur->proc->caps;
}

static long sys_uuid_get(u64 *frame)
{
    (void)frame;
    if (!rt_cur->proc)
        return -ES_EINVAL;
    return (long)rt_cur->proc->uuid;
}

static long sys_rlimit_self(u64 *frame)
{
    u32 fd = (u32)FR(0), ch = (u32)FR(1);

    if (!rt_cur->proc)
        return -ES_EINVAL;
    rt_fd_lower_limit(rt_cur->proc, fd);
    if (ch && ch < rt_cur->proc->max_child)
        rt_cur->proc->max_child = ch;
    return 0;
}

static long sys_openat(u64 *frame)
{
    char kpath[48];
    long r;

    if (!rt_cur->proc)
        return -ES_EINVAL;
    if (copy_in_str(kpath, FR(1), sizeof(kpath)) < 0)
        return -ES_EFAULT;
    kpath_norm(kpath);
    r = rt_fd_open(rt_cur->proc, kpath);
    if (r == -2 && (FR(2) & 0x40)) {
        r = rt_fd_create(rt_cur->proc, kpath);
    }
    return r;
}

static long sys_close(u64 *frame)
{
    if (!rt_cur->proc)
        return -ES_EINVAL;
    return rt_fd_close(rt_cur->proc, (int)FR(0));
}

static long sys_getdents64(u64 *frame)
{
    char *ub = (char *)FR(1);
    u32 len = (u32)FR(2);

    if (!rt_cur->proc)
        return -ES_EINVAL;
    if (!len || !access_ok(ub, len))
        return -ES_EFAULT;
    return rt_fd_getdents64(rt_cur->proc, (int)FR(0), ub, len);
}

static long sys_newfstatat(u64 *frame)
{
    char kpath[48];
    char st[144];
    void *up = (void *)FR(2);
    u32 mode = 0, size = 0;
    long r;
    u32 i;

    if (!rt_cur->proc)
        return -ES_EINVAL;
    if (copy_in_str(kpath, FR(1), sizeof(kpath)) < 0)
        return -ES_EFAULT;
    kpath_norm(kpath);
    if (!access_ok(up, sizeof(st)))
        return -ES_EFAULT;
    if ((r = rt_fd_fstatat(rt_cur->proc, kpath, &mode, &size)) < 0)
        return r;
    for (i = 0; i < sizeof(st); i++)
        st[i] = 0;
    *(u64 *)(void *)(st + 0) = 1;
    *(u64 *)(void *)(st + 8) = 2;
    *(u32 *)(void *)(st + 16) = mode;
    *(u32 *)(void *)(st + 20) = 1;
    *(u64 *)(void *)(st + 48) = size;
    *(u64 *)(void *)(st + 56) = 4096;
    *(u64 *)(void *)(st + 72) = (size + 511) / 512;
    return rt_copy_to_user(up, st, sizeof(st));
}

static long sys_dup3(u64 *frame)
{
    if (!rt_cur->proc)
        return -ES_EINVAL;
    return rt_fd_dup3(rt_cur->proc, (int)FR(0), (int)FR(1));
}

static long sys_fcntl(u64 *frame)
{
    return rt_fd_cloexec(rt_cur->proc, (int)FR(0), (long)FR(1), FR(2));
}

static long sys_clock_gettime(u64 *frame)
{
    u64 ts[2], ns;

    if (FR(0) > 1u)
        return -ES_EINVAL;
    ns = FR(0) == 0 ? rt_time_real_ns() : rt_time_mono_ns();
    ts[0] = ns / 1000000000ULL;
    ts[1] = ns % 1000000000ULL;
    return copy_to_user_checked((void *)FR(1), ts, sizeof(ts));
}

static long sys_clock_getres(u64 *frame)
{
    const u64 ts[2] = { 0, 1 };

    if (FR(0) > 1u)
        return -ES_EINVAL;
    return copy_to_user_checked((void *)FR(1), ts, sizeof(ts));
}

static long sys_nanosleep(u64 *frame)
{
    u64 ts[2], ns, period = 1000000000ULL / RT_HZ;

    if (copy_from_user_checked(ts, (const void *)FR(0), sizeof(ts)))
        return -ES_EFAULT;
    ns = ts[0] * 1000000000ULL + ts[1];
    if (ns == 0)
        return 0;
    rt_sleep_ticks((ns + period - 1) / period + 1);
    return 0;
}

static long sys_gettimeofday(u64 *frame)
{
    void *utv = (void *)FR(0);
    u64 tv[2], ns;

    if (!utv)
        return 0;
    ns = rt_time_real_ns();
    tv[0] = ns / 1000000000ULL;
    tv[1] = (ns % 1000000000ULL) / 1000ULL;
    return copy_to_user_checked(utv, tv, sizeof(tv));
}

static long sys_brk(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    u64 addr = FR(0);

    if (!p)
        return -ES_EINVAL;
    if (!p->brk)
        return 0;
    if (!addr)
        return (long)p->brk;
    if (addr < 0x40200000UL || addr >= 0x40E00000UL)
        return (long)p->brk;
    if (addr > p->brk) {
        if (!rt_as_mmap(p, p->brk, addr - p->brk))
            return (long)p->brk;
    }
    p->brk = addr;
    return (long)p->brk;
}

static long sys_getrandom(u64 *frame)
{
    void *ub = (void *)FR(0);
    u32 len = (u32)FR(1);
    char kb[512];

    if (len > sizeof(kb))
        return -ES_EINVAL;
    if (len && !access_ok(ub, len))
        return -ES_EFAULT;
    rt_rng_fill(kb, len);
    return rt_copy_to_user(ub, kb, len) ? -ES_EFAULT : (long)len;
}

static long sys_uid0(u64 *frame)
{
    (void)frame;
    return 0;
}

static long sys_hvc(u64 *frame)
{
    long fn = (long)FR(0);

    switch (fn) {
    case 1:
        hvc_yield();
        return 0;
    case 2:
        hvc_host();
        return 0;
    case 3:
        hvc_exit();
        __builtin_unreachable();
    default:
        return -ES_EINVAL;
    }
}

static void k_selftest(void)
{
    u64 sum = 0;
    unsigned int i;

    for (i = 0; i < 100; i++) {
        sum += i;
        __asm__ volatile("" : "+r"(sum));
        uart_putc('.');
    }
    if (sum == 4950)
        rt_puts("\nselftest OK\n");
    else
        rt_puts("\nselftest FAIL\n");
}

static const char *wsrc_name(u32 w)
{
    static const char *const n[] = { "-", "rx", "sem", "mut",
                                     "futx", "msg", "slep" };

    return w < 7 ? n[w] : "?";
}

static void k_ps(void)
{
    unsigned int idx;
    rt_task_t *t = rt_ps_first(&idx);
    rt_puts("ps: task table (prio 0 high)\n");
    while (t) {
        if (t->state != RT_FREE && t->state != RT_DEAD) {
            rt_puts("  ");
            rt_puts(t->name);
            rt_puts(" prio ");
            rt_puts_u64("", t->prio, "");
            rt_puts("  ");
            rt_puts(rt_state_name(t->state));
            rt_puts(" blk ");
            rt_puts(wsrc_name(t->wait_src));
            rt_puts(" stk ");
            if (idx < RT_POOL_MAX)
                rt_puts_u64("", rt_cur_stack_margin(idx), "");
            else
                rt_puts("-");
            rt_puts("\n");
        }
        t = rt_ps_next(&idx);
    }
}

static void k_stackcheck(void)
{
    unsigned int idx = 0;
    int bad = 0;
    rt_task_t *t = rt_ps_first(&idx);

    while (t) {
        if (t->state != RT_FREE && t->state != RT_DEAD &&
            idx < RT_POOL_MAX) {
            rt_puts("stk: ");
            rt_puts(t->name);
            rt_puts_u64(" margin ", rt_cur_stack_margin(idx), "\n");
            if (rt_stack_slot_ok(idx) == 0) {
                rt_puts("stk: magic BAD in ");
                rt_puts(t->name);
                rt_puts("\n");
                bad = 1;
            }
        }
        t = rt_ps_next(&idx);
    }
    if (!bad)
        rt_puts("stk: magic ok\n");
}

static void k_spawned_task(void *arg)
{
    rt_puts((const char *)arg);
    rt_puts(": hello from task\n");
}

static void k_spawn(const char *uname)
{
    static char spawn_name[12];
    const char *nm = uname;
    unsigned int i;

    for (i = 0; i < sizeof(spawn_name) - 1 && nm[i]; i++)
        spawn_name[i] = nm[i];
    spawn_name[i] = '\0';
    if (i == 0) {
        rt_puts("usage: spawn <name>\n");
    } else if (!rt_task_create(spawn_name, k_spawned_task, spawn_name, 8)) {
        rt_puts("spawn: pool full\n");
    }
}

static void k_fpstat(void)
{
    rt_puts_u64("lazy: ", rt_fp_stat_total(), " switches, ");
    rt_puts_u64("", rt_fp_saves, " fp-saves\n");
}

static long sys_demo_string(long id, u64 uptr, u32 period)
{
    char args[64];

    if (copy_in_str(args, uptr, sizeof(args)))
        return -ES_EFAULT;
    switch (id) {
    case RT_U_SPAWN:    k_spawn(args); break;
    case RT_U_LOGLEVEL: k_loglevel_args(args); break;
    case RT_U_LOGCTRL:  k_logctrl(args); break;
    case RT_U_HAM_ADD:  k_ham_add(args, period); break;
    case RT_U_HAM_BEAT: k_ham_beat(args); break;
    }
    return 0;
}

static int syscall_fault_probe(void);

static long sys_demo(u64 *frame)
{
    long id = (long)FR(0);

    switch (id) {
    case RT_U_SECPROBE:
        if (!rt_cur->proc || !mmap_prot_ok(FR(2)))
            return -ES_EINVAL;
        if (rt_as_secprobe(rt_cur->proc, FR(1), (u32)FR(2)))
            return -1;
        return (FR(2) & ES_PROT_EXEC) ? syscall_fault_probe() : 0;
    case RT_U_SELFTEST:  k_selftest();   break;
    case RT_U_PS:         k_ps();         break;
    case RT_U_SPAWN:
    case RT_U_LOGLEVEL:
    case RT_U_LOGCTRL:
    case RT_U_HAM_ADD:
    case RT_U_HAM_BEAT:
        return sys_demo_string(id, FR(1), (u32)FR(2));
    case RT_U_FP:
        if (rt_task_create("fptest", rt_fp_task, NULL, 12))
            rt_puts("fp: task spawned\n");
        else
            rt_puts("fp: pool full\n");
        break;
    case RT_U_SEMDEMO:    rt_demo_sem();   break;
    case RT_U_MUTEXDEMO:  rt_demo_mutex(); break;
    case RT_U_PIDEMO:     rt_demo_pi();    break;
    case RT_U_FPDUAL:     rt_demo_fpdual();break;
    case RT_U_EVENTDEMO:  rt_demo_event(); break;
    case RT_U_QUEUEDEMO:  rt_demo_queue(); break;
    case RT_U_SMPDEMO:    rt_demo_smp();   break;
    case RT_U_SMPSTAT:    rt_demo_smpstat(); break;
    case RT_U_IPIDEMO:    rt_demo_ipi();   break;
    case RT_U_FPSMP:      rt_demo_fpsmp(); break;
    case RT_U_TMODEMO:    rt_demo_tmo();   break;
    case RT_U_SWTDEMO:    rt_demo_swt();   break;
    case RT_U_IRQDEMO:    rt_demo_irq();   break;
    case RT_U_LOWDEMO:    rt_demo_low();   break;
    case RT_U_STKDEMO:    rt_demo_stk();   break;
    case RT_U_STACKCHECK: k_stackcheck(); break;
    case RT_U_OVERFLOW:  rt_demo_overflow(); break;
    case RT_U_FPSTAT:     k_fpstat();      break;
    case RT_U_HB:
        rt_puts_u64("rtos: alive tick=", rt_ticks, "\n");
        break;
    case RT_U_SLEEP:
        rt_sleep_ticks((u64)FR(1) * RT_HZ);
        break;
    case RT_U_IPCDEMO:
        if (!rt_task_create("ipcspin", rt_msg_demo_spinner,
                            (void *)30UL, 6))
            rt_puts("ipc: spinner full\n");
        if (!rt_task_create("ipcsrv", rt_msg_demo_server, NULL, 20))
            rt_puts("ipc: server full\n");
        break;
    case RT_U_PULSEDEMO:
        if (!rt_task_create("pulsesrv", rt_msg_pulse_server, NULL, 8))
            rt_puts("ipc: pulse server full\n");
        break;
    case RT_U_LONGDEMO:
        if (!rt_task_create("longsrv", rt_msg_long_server, NULL, 8))
            rt_puts("ipc: long server full\n");
        break;
    case RT_U_CALLTRACE:
        rt_calltrace();
        break;
    case RT_U_ABORTDEMO:
        if (!rt_task_create("abortsrv", rt_msg_abort_server, NULL, 8))
            rt_puts("ipc: abort server full\n");
        break;
    case RT_U_FUPOKE:
        rt_futex_poke(rt_cur->proc, FR(1), FR(2) ? FR(2) : 30);
        break;
    case RT_U_APS:
        rt_aps_demo();
        break;
    case RT_U_MPART_ALLOC:
        return rt_mpart_alloc("mpdemo", (u32)FR(1));
    case RT_U_MPART_ATTACH:
        rt_mpart_attach(rt_cur->proc, (int)FR(1));
        break;
    case RT_U_MPART_FREE:
        rt_mpart_free((int)FR(1));
        break;
    case RT_U_LOGDEMO:    k_logdemo(FR(1)); break;
    case RT_U_LOGMODS:    k_logmods();      break;
    case RT_U_LOGDUMP:    k_logdump();      break;
    case RT_U_HAM_LS:      k_ham_ls();    break;
    case RT_U_DBGDEMO:     k_dbgdemo();   break;
    case RT_U_PSCIDEMO:    k_pscidemo();  break;
    case RT_U_PSCIOFF:     k_pscioff();   break;
    case RT_U_PSCIRESET:   k_pscireset(); break;
    case RT_U_PARTS:
        rt_cpart_show();
        rt_mpart_show();
        break;
    case RT_U_CRASHINFO:
        rt_crash_show();
        break;
    case RT_U_HEALTH:
        rt_health_show();
        break;

    default:
        return -ES_EINVAL;
    }
    return 0;
}

typedef long (*rt_sysfn_t)(u64 *frame);

static long sys_ni(u64 *frame)
{
    (void)frame;
    return -ES_ENOSYS;
}

static rt_sysfn_t table[ES_NR_MAX];

static rt_task_t *sched_target(long pid, struct rt_proc **pp)
{
    struct rt_proc *p = rt_cur->proc;

    if (!p)
        return NULL;
    if (pid <= 0) {
        if (pp)
            *pp = p;
        return p->leader;
    }
    p = rt_proc_lookup((int)pid);
    if (!p)
        return NULL;
    if (pp)
        *pp = p;
    return p->leader;
}

static void sched_apply_prio(rt_task_t *t, u32 np)
{
    rt_pi_refresh(t, np);
}

static long sys_sched_getparam(u64 *frame)
{
    rt_task_t *t = sched_target((long)FR(0), NULL);
    u32 prio;

    if (!t)
        return -ES_EINVAL;
    prio = t->base_prio;
    return copy_to_user_checked((void *)FR(1), &prio, sizeof(prio));
}

static long sys_sched_setparam(u64 *frame)
{
    rt_task_t *t = sched_target((long)FR(0), NULL);
    u32 prio;

    if (!t)
        return -ES_EINVAL;
    if (copy_from_user_checked(&prio, (const void *)FR(1), sizeof(prio)))
        return -ES_EFAULT;
    if (prio >= 32u)
        return -ES_EINVAL;
    sched_apply_prio(t, prio);
    return 0;
}

static long sys_sched_setscheduler(u64 *frame)
{
    rt_task_t *t = sched_target((long)FR(0), NULL);
    u32 prio;

    /* The scheduler still uses the same priority queue for either policy. */
    if (!t || (long)FR(1) > SCHED_FIFO)
        return -ES_EINVAL;
    if (copy_from_user_checked(&prio, (const void *)FR(2), sizeof(prio)))
        return -ES_EFAULT;
    if (prio >= 32u)
        return -ES_EINVAL;
    sched_apply_prio(t, prio);
    return 0;
}

static long sys_sched_getscheduler(u64 *frame)
{
    if (!sched_target((long)FR(0), NULL))
        return -ES_ESRCH;
    return SCHED_FIFO;
}

static long sys_sched_yield(u64 *frame)
{
    (void)frame;
    rt_sched();
    return 0;
}

static long sys_sched_get_priority_max(u64 *frame)
{
    (void)frame;
    return 31;
}

static long sys_sched_get_priority_min(u64 *frame)
{
    (void)frame;
    return 0;
}

static long sys_sched_rr_get_interval(u64 *frame)
{
    const u64 ts[2] = { 0, (u64)RT_SLICE * 10 * 1000 * 1000 };
    void *uts = (void *)FR(1);

    if (!access_ok(uts, sizeof(ts)))
        return -ES_EFAULT;
    if (!sched_target((long)FR(0), NULL))
        return -ES_ESRCH;
    return rt_copy_to_user(uts, ts, sizeof(ts));
}

static long sys_sched_setaffinity(u64 *frame)
{
    rt_task_t *t = sched_target((long)FR(0), NULL);
    u32 mask;

    if (!t)
        return -ES_EINVAL;
    if (copy_from_user_checked(&mask, (const void *)FR(2), sizeof(mask)))
        return -ES_EFAULT;
    mask &= 3u;
    if (!mask)
        return -ES_EINVAL;
    t->cpu = (mask & 1u) ? 0 : 1;  /* Takes effect on the next enqueue. */
    return 0;
}

static long sys_sched_getaffinity(u64 *frame)
{
    rt_task_t *t = sched_target((long)FR(0), NULL);
    u32 mask;

    if (!t)
        return -ES_EFAULT;
    mask = 1u << t->cpu;
    return copy_to_user_checked((void *)FR(2), &mask, sizeof(mask))
           ? -ES_EFAULT : (long)sizeof(mask);
}

static long sys_getcpu(u64 *frame)
{
    void *ucpu = (void *)FR(0), *unode = (void *)FR(1);
    u32 cpu = rt_cpu_id(), node = 0;

    if ((ucpu && !access_ok(ucpu, sizeof(cpu))) ||
        (unode && !access_ok(unode, sizeof(node))))
        return -ES_EFAULT;
    if ((ucpu && rt_copy_to_user(ucpu, &cpu, sizeof(cpu))) ||
        (unode && rt_copy_to_user(unode, &node, sizeof(node))))
        return -ES_EFAULT;
    return 0;
}

static long sys_setpriority(u64 *frame)
{
    rt_task_t *t = sched_target((long)FR(1), NULL);
    long n = (long)FR(2);

    if ((long)FR(0) != 0)
        return -ES_EINVAL;
    if (!t || n < -20 || n > 19)
        return -ES_EINVAL;
    sched_apply_prio(t, (u32)(n < 0 ? 16 - ((-n + 1) >> 1)
                                    : 16 + (n >> 1) + (n & 1)));
    return 0;
}

static long sys_getpriority(u64 *frame)
{
    rt_task_t *t = sched_target((long)FR(1), NULL);

    if ((long)FR(0) != 0 || !t)
        return -ES_EINVAL;
    return (long)t->base_prio >= 16 ? ((long)t->base_prio - 16) * 2
                                    : -((17 - (long)t->base_prio) * 2);
}

static long sys_rt_sigpending(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    u64 set = p ? ((u64)p->sig_pending | rt_cur->sig_pending) : 0;

    return copy_to_user_checked((void *)FR(0), &set, sizeof(set));
}

static long sys_rt_sigsuspend(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    u32 old;
    u64 mask;

    if (!p)
        return -ES_EINVAL;
    if (copy_from_user_checked(&mask, (const void *)FR(0), sizeof(mask)))
        return -ES_EFAULT;
    old = p->sig_blocked;
    p->sig_blocked = (u32)mask;
    /* Publish the blocked state before allowing signal delivery. */
    for (;;) {
        u64 d;

        if ((p->sig_pending | rt_cur->sig_pending) & ~p->sig_blocked)
            break;
        d = rt_daif_save();
        if ((p->sig_pending | rt_cur->sig_pending) & ~p->sig_blocked) {
            rt_daif_load(d);
            break;
        }
        rt_cur->wait_mask = RT_SIG_BIT;
        rt_rdy_leave(rt_cur, RT_BLOCK);
        rt_daif_load(d);
        rt_sched();
        rt_cur->wait_mask = 0;
    }
    p->sig_retmask = old;
    p->sig_suspflag = 1;
    return -4;
}

static long sys_sigaltstack(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    const void *unew = (const void *)FR(0);
    void *uold = (void *)FR(1);
    u64 new[2], old[2];           /* Existing registration ABI: SP, size. */

    if (!p)
        return -ES_EINVAL;
    if (unew && copy_from_user_checked(new, unew, sizeof(new)))
        return -ES_EFAULT;
    old[0] = p->sig_altsp;
    old[1] = p->sig_altsize;
    if (uold && copy_to_user_checked(uold, old, sizeof(old)))
        return -ES_EFAULT;
    if (unew) {
        p->sig_altsp = new[0];
        p->sig_altsize = (u32)new[1];
    }
    return 0;
}

static long sys_setsid(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;

    (void)frame;
    if (!p)
        return -ES_EPERM;
    p->sid = p->pid;
    p->pgid = p->pid;
    return (long)p->pid;
}

static long sys_getsid(u64 *frame)
{
    struct rt_proc *p = (long)FR(0) <= 0 ? rt_cur->proc
                                         : rt_proc_lookup((int)FR(0));

    return p ? (long)p->sid : -ES_ESRCH;
}

static long sys_setpgid(u64 *frame)
{
    struct rt_proc *p = (long)FR(0) <= 0 ? rt_cur->proc
                                         : rt_proc_lookup((int)FR(0));
    struct rt_proc *g;

    if (!p)
        return -ES_ESRCH;
    g = (long)FR(1) <= 0 ? NULL : rt_proc_lookup((int)FR(1));
    if (g)
        p->pgid = g->pgid;
    else
        p->pgid = p->pid;
    return 0;
}

static long sys_getpgid(u64 *frame)
{
    struct rt_proc *p = (long)FR(0) <= 0 ? rt_cur->proc
                                         : rt_proc_lookup((int)FR(0));

    return p ? (long)p->pgid : -ES_ESRCH;
}

static long sys_set_robust_list(u64 *frame)
{
    if (!rt_cur->proc)
        return -ES_EINVAL;
    rt_cur->robust_head = FR(0);
    rt_cur->robust_len = (u32)FR(1);
    return 0;
}

static long sys_get_robust_list(u64 *frame)
{
    long who = (long)FR(0);
    rt_task_t *t = NULL;
    void *uhead = (void *)FR(1), *ulen = (void *)FR(2);
    u64 head;
    u32 len;

    if (who <= 0) {
        t = rt_cur->proc ? rt_cur : NULL;
    } else {
        struct rt_proc *p = rt_proc_lookup((int)who);

        if (p) {
            t = p->leader;
        } else {
            unsigned int idx;
            rt_task_t *cand;

            for (cand = rt_ps_first(&idx); cand; cand = rt_ps_next(&idx)) {
                if (cand->state != RT_FREE && cand->state != RT_DEAD &&
                    cand->state != RT_CREATING && cand->proc &&
                    cand->tid && cand->tid == (u64)who) {
                    t = cand;
                    break;
                }
            }
        }
    }
    if (!t)
        return -ES_ESRCH;
    head = t->robust_head;
    len = t->robust_len;
    if (!access_ok(uhead, sizeof(head)) || (ulen && !access_ok(ulen, sizeof(len))))
        return -ES_EFAULT;
    if (rt_copy_to_user(uhead, &head, sizeof(head)) ||
        (ulen && rt_copy_to_user(ulen, &len, sizeof(len))))
        return -ES_EFAULT;
    return 0;
}

static long sys_uname(u64 *frame)
{
    static const char fields[6][65] = {
        "eshine-os", "eshine-os", "27.04", "eshine-rtos 27.04-dev",
        "aarch64", "(none)"
    };

    return copy_to_user_checked((void *)FR(0), fields, sizeof(fields));
}

static struct rt_ptimer *ptimer_find(struct rt_proc *p, u64 id)
{
    if (id == 0 || id > 8u || ptimer_pool[id - 1].owner != p)
        return NULL;
    return &ptimer_pool[id - 1];
}

static struct rt_ptimer *ptimer_free_slot(void)
{
    u32 i;

    for (i = 0; i < 8; i++)
        if (!ptimer_pool[i].owner)
            return &ptimer_pool[i];
    return NULL;
}

static struct rt_ptimer *itimer_find(struct rt_proc *p)
{
    u32 i;

    for (i = 0; i < 8; i++)
        if (ptimer_pool[i].owner == p && ptimer_pool[i].is_itimer)
            return &ptimer_pool[i];
    return NULL;
}

static void ptimer_snapshot(const struct rt_ptimer *pt, u64 spec[4])
{
    u64 now = rt_ticks;
    u64 interval = pt ? pt->interval_ns : 0;
    u64 deadline = pt ? pt->tm.deadline : 0;
    u64 remaining = deadline > now ? (deadline - now) * 10000000ULL : 0;

    spec[0] = interval / 1000000000ULL;
    spec[1] = interval % 1000000000ULL;
    spec[2] = remaining / 1000000000ULL;
    spec[3] = remaining % 1000000000ULL;
}

static void ptimer_arm(struct rt_ptimer *pt, const u64 spec[4])
{
    u64 interval = spec[0] * 1000000000ULL + spec[1];
    u64 value = spec[2] * 1000000000ULL + spec[3];

    rt_timer_stop(&pt->tm);
    pt->interval_ns = interval;
    if (value) {
        u64 ticks = (value + 9999999ULL) / 10000000ULL;

        rt_timer_start(&pt->tm, ticks ? ticks : 1, interval != 0);
    }
}

static long sys_timer_create(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    struct {
        u64 value;
        u32 signo, notify, tid, pad;
    } ev;
    struct rt_ptimer *pt;
    u64 d, id;
    long status;

    if (!p || FR(0) > 1u)
        return -ES_EINVAL;
    if (copy_from_user_checked(&ev, (const void *)FR(1), sizeof(ev)) ||
        !access_ok((void *)FR(2), sizeof(id)))
        return -ES_EFAULT;
    if (ev.notify != 4 || ev.signo == 0 || ev.signo >= RT_SIG_MAX)
        return -ES_EINVAL;

    /* No slot is published until its ID has reached user space. */
    d = rt_spin_lock(&ptimer_slots_lock);
select_slot:
    if (p->state != RT_PROC_RUN) {
        status = -ES_ESRCH;
        goto out;
    }
    pt = ptimer_free_slot();
    if (!pt) {
        status = -ES_ENOMEM;
        goto out;
    }
    id = (u64)(pt - ptimer_pool) + 1;
    rt_spin_unlock(&ptimer_slots_lock, d);
    if (copy_to_user_checked((void *)FR(2), &id, sizeof(id)))
        return -ES_EFAULT;
    d = rt_spin_lock(&ptimer_slots_lock);
    if (pt->owner || p->state != RT_PROC_RUN)
        goto select_slot;
    status = 0;
    timer_generation[id - 1]++;
    pt->slot = (int)(id - 1);
    pt->interval_ns = 0;
    pt->overrun = 0;
    pt->is_itimer = 0;
    pt->value = ev.value;
    pt->signo = (int)ev.signo;
    pt->target_tid = ev.tid;
    rt_timer_init(&pt->tm, ptimer_fire, pt);
    pt->owner = p;
out:
    rt_spin_unlock(&ptimer_slots_lock, d);
    return status;
}

static long sys_timer_delete(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    u64 d = rt_spin_lock(&ptimer_slots_lock);
    struct rt_ptimer *pt = p ? ptimer_find(p, FR(0)) : NULL;

    if (pt) {
        rt_timer_stop(&pt->tm);
        pt->owner = NULL;
        timer_generation[pt - ptimer_pool]++;
        timer_retired[pt - ptimer_pool]++;
    }
    rt_spin_unlock(&ptimer_slots_lock, d);
    return pt ? 0 : -ES_EINVAL;
}

static long sys_timer_settime(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    void *uold = (void *)FR(3);
    u64 id = FR(0), d, spec[4], old[4];
    struct rt_ptimer *pt;

    if (!p || !id || id > 8)
        return -ES_EINVAL;
    if (copy_from_user_checked(spec, (const void *)FR(2), sizeof(spec)))
        return -ES_EFAULT;
    d = rt_spin_lock(&ptimer_slots_lock);
    pt = ptimer_find(p, id);
    if (!pt) {
        rt_spin_unlock(&ptimer_slots_lock, d);
        return -ES_EINVAL;
    }
    while (uold) {
        u64 generation = timer_generation[id - 1];
        u64 retired = timer_retired[id - 1];

        ptimer_snapshot(pt, old);
        rt_spin_unlock(&ptimer_slots_lock, d);
        if (copy_to_user_checked(uold, old, sizeof(old)))
            return -ES_EFAULT;
        d = rt_spin_lock(&ptimer_slots_lock);
        if (generation == timer_generation[id - 1])
            break;
        /* Refresh the snapshot on rearm, never follow a recycled ID. */
        if (retired != timer_retired[id - 1]) {
            rt_spin_unlock(&ptimer_slots_lock, d);
            return -ES_EINVAL;
        }
    }
    ptimer_arm(pt, spec);
    timer_generation[id - 1]++;
    rt_spin_unlock(&ptimer_slots_lock, d);
    return 0;
}

static long sys_timer_gettime(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    u64 d = rt_spin_lock(&ptimer_slots_lock);
    struct rt_ptimer *pt = p ? ptimer_find(p, FR(0)) : NULL;
    u64 spec[4];

    if (pt)
        ptimer_snapshot(pt, spec);
    rt_spin_unlock(&ptimer_slots_lock, d);
    if (!pt)
        return -ES_EINVAL;
    return copy_to_user_checked((void *)FR(1), spec, sizeof(spec));
}

static long sys_timer_getoverrun(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    u64 d = rt_spin_lock(&ptimer_slots_lock);
    struct rt_ptimer *pt = p ? ptimer_find(p, FR(0)) : NULL;
    long status = -ES_EINVAL;

    if (pt) {
        status = (long)pt->overrun;
        pt->overrun = 0;
    }
    rt_spin_unlock(&ptimer_slots_lock, d);
    return status;
}

static long sys_setitimer(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    struct rt_ptimer *pt;
    void *uold = (void *)FR(2);
    u64 d, spec[4], old[4];
    long status = 0;

    if (!p || (long)FR(0) != 0)
        return -ES_EINVAL;
    if (copy_from_user_checked(spec, (const void *)FR(1), sizeof(spec)))
        return -ES_EFAULT;

    d = rt_spin_lock(&ptimer_slots_lock);
snapshot_again:
    if (p->state != RT_PROC_RUN) {
        status = -ES_ESRCH;
        goto out;
    }
    pt = itimer_find(p);
    if (uold)
        ptimer_snapshot(pt, old);
    if (!pt)
        pt = ptimer_free_slot();
    if (!pt) {
        status = -ES_ENOMEM;
        goto out;
    }
    if (uold) {
        u64 generation = timer_generation[pt - ptimer_pool];

        rt_spin_unlock(&ptimer_slots_lock, d);
        if (copy_to_user_checked(uold, old, sizeof(old)))
            return -ES_EFAULT;
        d = rt_spin_lock(&ptimer_slots_lock);
        if (generation != timer_generation[pt - ptimer_pool] ||
            p->state != RT_PROC_RUN || (!pt->owner && itimer_find(p)))
            goto snapshot_again;
    }
    if (!pt->owner) {
        pt->is_itimer = 1;
        pt->signo = 14;
        pt->target_tid = 0;
        pt->value = 0;
        pt->overrun = 0;
        rt_timer_init(&pt->tm, ptimer_fire, pt);
        pt->owner = p;
    }
    ptimer_arm(pt, spec);
    timer_generation[pt - ptimer_pool]++;
out:
    rt_spin_unlock(&ptimer_slots_lock, d);
    return status;
}

static long sys_getitimer(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    u64 d, spec[4];

    if (!p || (long)FR(0) != 0)
        return -ES_EINVAL;
    d = rt_spin_lock(&ptimer_slots_lock);
    ptimer_snapshot(itimer_find(p), spec);
    rt_spin_unlock(&ptimer_slots_lock, d);
    return copy_to_user_checked((void *)FR(1), spec, sizeof(spec));
}

/* Exercise handlers on a private frame after the probe verified user text
 * is RX. No caller-supplied address is used for the negative tests. */
static int syscall_fault_probe(void)
{
    extern char __user_start[];
    u64 args[34] = {0};
    u64 *frame = args;
    u64 rx = (u64)__user_start;

    FR(0) = 0;
    if (sys_nanosleep(frame) != -ES_EFAULT ||
        sys_name_open(frame) != -ES_EFAULT ||
        sys_futex(frame) != -ES_EFAULT ||
        sys_timer_create(frame) != -ES_EFAULT ||
        sys_setitimer(frame) != -ES_EFAULT)
        return -1;
    FR(0) = 1;
    if (sys_timer_settime(frame) != -ES_EFAULT)
        return -1;
    FR(0) = 0;
    FR(1) = rx;
    if (sys_clock_gettime(frame) != -ES_EFAULT ||
        sys_clock_getres(frame) != -ES_EFAULT ||
        sys_getcpu(frame) != -ES_EFAULT ||
        sys_sigaltstack(frame) != -ES_EFAULT ||
        sys_getitimer(frame) != -ES_EFAULT)
        return -1;
    FR(0) = rx;
    if (sys_uname(frame) != -ES_EFAULT)
        return -1;
    rt_puts("secprobe: syscall EFAULT ok\n");
    return 0;
}

static long sys_ppoll(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    struct pollfd {
        int fd;
        u16 events;
        u16 revents;
    } kfds[16];
    u64 ufds = FR(0), ts = FR(2);
    u32 n = (u32)FR(1), i;
    u64 start = 0, timeout = 0;
    long ready;

    if (!p || !n || n > 16u)
        return -ES_EINVAL;
    if (copy_from_user_checked(kfds, (const void *)ufds,
                               (u64)n * sizeof(kfds[0])))
        return -ES_EFAULT;
    if (ts) {
        const u64 tick_ns = 1000000000ULL / RT_HZ;
        u64 kts[2], fractional_ticks;

        if (copy_from_user_checked(kts, (const void *)ts, sizeof(kts)))
            return -ES_EFAULT;
        if (kts[1] >= 1000000000ULL)
            return -ES_EINVAL;
        fractional_ticks = (kts[1] + tick_ns - 1) / tick_ns;
        if (kts[0] > (__INT64_MAX__ - fractional_ticks) / RT_HZ)
            return -ES_EINVAL;
        timeout = kts[0] * RT_HZ + fractional_ticks;
        start = rt_ticks;
    }
    for (;;) {
        ready = 0;
        for (i = 0; i < n; i++) {
            int fd = kfds[i].fd;
            u16 ev = kfds[i].events;
            u16 rev = 0;
            long r;

            if (fd < 0)
                rev = 0x20;
            else {
                r = rt_fd_poll(p, fd);
                if (r == 1 && (ev & 1u))
                    rev |= 1u;
                if (r >= 0 && (ev & 4u))
                    rev |= 4u;
                if (r < 0)
                    rev = 0x20;
            }
            kfds[i].revents = rev;
            if (rev)
                ready++;
        }
        if (ready || (ts && rt_ticks - start >= timeout)) {
            for (i = 0; i < n; i++) {
                u64 offset = i * sizeof(kfds[0]) +
                             __builtin_offsetof(struct pollfd, revents);

                if (rt_copy_to_user((void *)(ufds + offset), &kfds[i].revents,
                                    sizeof(kfds[i].revents)))
                    return -ES_EFAULT;
            }
            return ready;
        }
        rt_sleep_ticks(1);
    }
}

static long sys_socket(u64 *frame)
{
    if (!rt_cur->proc)
        return -ES_EINVAL;
    if (FR(0) == 2) {
        if (FR(1) != 2 || (FR(2) != 0 && FR(2) != 17))
            return -ES_EPROTONOSUPPORT;
        return rt_fd_socket(rt_cur->proc, 1);
    }
    if (FR(0) != 1)
        return -ES_EAFNOSUPPORT;
    if (FR(1) != 1)
        return -ES_EPROTONOSUPPORT;
    return rt_fd_socket(rt_cur->proc, 0);
}

static long sys_sockpath(u64 *frame, struct rt_open_file *bind_file)
{
    const char *uaddr = (const char *)FR(1);
    u64 addrlen = FR(2), pathlen;
    u16 family;
    char kpath[RT_SOCK_PATH];
    u32 i;

    if (addrlen <= sizeof(family))
        return -ES_EINVAL;
    if (copy_from_user_checked(&family, uaddr, sizeof(family)))
        return -ES_EFAULT;
    if (family != 1)
        return -ES_EAFNOSUPPORT;
    pathlen = addrlen - sizeof(family);
    for (i = 0; i < sizeof(kpath) && i < pathlen; i++) {
        if (copy_from_user_checked(&kpath[i], uaddr + sizeof(family) + i, 1))
            return -ES_EFAULT;
        if (!kpath[i])
            break;
    }
    if (i == sizeof(kpath))
        return -ES_ENAMETOOLONG;
    kpath[i] = '\0';
    return bind_file ? rt_fd_bind_file(bind_file, kpath)
                     : rt_fd_connect(rt_cur->proc, (int)FR(0), kpath);
}

static int udp_address(struct rt_udp_addr *addr, const void *user, u64 len)
{
    if (len < sizeof(*addr))
        return -ES_EINVAL;
    if (!access_ok(user, sizeof(*addr)) ||
        rt_copy_from_user(addr, user, sizeof(*addr)))
        return -ES_EFAULT;
    return addr->family == 2 ? 0 : -ES_EAFNOSUPPORT;
}

static int udp_ip_matches(const u8 *ip, u8 last)
{
    return ip[0] == 10 && ip[1] == 0 && ip[2] == 0 && ip[3] == last;
}

static u16 udp_port(const struct rt_udp_addr *addr)
{
    return (u16)((u16)addr->port[0] << 8 | addr->port[1]);
}

static long sys_bind_file(u64 *frame, struct rt_open_file *file)
{
    struct rt_udp_addr addr;
    struct rt_fdreq req;
    int ret;

    if (!rt_fd_is_udp(file))
        return sys_sockpath(frame, file);
    ret = udp_address(&addr, (const void *)FR(1), FR(2));
    if (ret < 0)
        return ret;
    if ((addr.ip[0] | addr.ip[1] | addr.ip[2] | addr.ip[3]) &&
        !udp_ip_matches(addr.ip, 1))
        return -99;
    fd_zero(&req, sizeof(req));
    req.op = RT_FDOP_BIND;
    req.a = udp_port(&addr);
    return rt_fd_udp(file, &req, NULL);
}

static long sys_bind(u64 *frame)
{
    struct rt_open_file *file = rt_fd_get(rt_cur->proc, (int)FR(0), NULL);
    long status;

    if (!file)
        return rt_cur->proc ? -ES_EBADF : -ES_EINVAL;
    status = sys_bind_file(frame, file);
    rt_fd_put(file);
    return status;
}

static long sys_listen(u64 *frame)
{
    if (!rt_cur->proc)
        return -ES_EINVAL;
    return rt_fd_listen(rt_cur->proc, (int)FR(0), (long)FR(1));
}

static long sys_accept(u64 *frame)
{
    (void)frame;
    if (!rt_cur->proc)
        return -ES_EINVAL;
    return rt_fd_accept(rt_cur->proc, (int)FR(0));
}

static long sys_connect(u64 *frame)
{
    if (!rt_cur->proc)
        return -ES_EINVAL;
    return sys_sockpath(frame, NULL);
}

static long sys_udp_sendto(u64 *frame, struct rt_open_file *file)
{
    struct rt_fdreq req;
    struct rt_udp_addr addr;
    const void *buf = (const void *)FR(1);
    u64 len = FR(2);
    int ret;

    if (FR(3) & ~0x40UL)
        return -95;
    if (len > RT_FD_DATA)
        return -90;
    ret = udp_address(&addr, (const void *)FR(4), FR(5));
    if (ret < 0)
        return ret;
    if (!udp_ip_matches(addr.ip, 2) && !udp_ip_matches(addr.ip, 1))
        return -101;
    fd_zero(&req, sizeof(req));
    if (len && (!access_ok(buf, len) || rt_copy_from_user(req.data, buf, len)))
        return -ES_EFAULT;
    req.op = RT_FDOP_UDP_SEND;
    req.a = (u32)len;
    req.rsv = udp_port(&addr) |
              (udp_ip_matches(addr.ip, 1) ? RT_UDP_SEND_LOCAL : 0u);
    return rt_fd_udp(file, &req, NULL);
}

static long sys_udp_recvfrom(u64 *frame, struct rt_open_file *file)
{
    struct rt_fdreq req;
    struct rt_udp_packet packet;
    void *buf = (void *)FR(1);
    void *addr = (void *)FR(4);
    void *addrlen = (void *)FR(5);
    u32 size = sizeof(packet.addr);
    u32 supplied;
    long ret;

    /* This slice implements explicit nonblocking receive. */
    if (FR(3) != 0x40UL)
        return -95;
    fd_zero(&req, sizeof(req));
    req.op = RT_FDOP_UDP_RECV;
    req.a = FR(2) > RT_FD_DATA ? RT_FD_DATA : (u32)FR(2);
    if (req.a && !access_ok(buf, req.a))
        return -ES_EFAULT;
    if (addr) {
        if (!access_ok(addrlen, sizeof(supplied)) ||
            rt_copy_from_user(&supplied, addrlen, sizeof(supplied)))
            return -ES_EFAULT;
        if (supplied > size)
            supplied = size;
        if (supplied && !access_ok(addr, supplied))
            return -ES_EFAULT;
    } else {
        supplied = 0;
    }
    ret = rt_fd_udp(file, &req, &packet);
    if (ret < 0)
        return ret;
    if ((ret && rt_copy_to_user(buf, packet.data, (u64)ret)) ||
        (supplied && rt_copy_to_user(addr, &packet.addr, supplied)) ||
        (addr && rt_copy_to_user(addrlen, &size, sizeof(size))))
        return -ES_EFAULT;
    return ret;
}

static long sys_sendto_file(u64 *frame, struct rt_open_file *file)
{
    const char *ub = (const char *)FR(1);
    u64 len = FR(2);
    char kbuf[64];

    if (rt_fd_is_udp(file))
        return sys_udp_sendto(frame, file);
    if (len > sizeof(kbuf))
        len = sizeof(kbuf);
    if (len && copy_from_user_checked(kbuf, ub, len))
        return -ES_EFAULT;
    return rt_fd_write_file(file, kbuf, (u32)len);
}

static long sys_sendto(u64 *frame)
{
    struct rt_open_file *file = rt_fd_get(rt_cur->proc, (int)FR(0), NULL);
    long status;

    if (!file)
        return -ES_EBADF;
    status = sys_sendto_file(frame, file);
    rt_fd_put(file);
    return status;
}

static long sys_recvfrom_file(u64 *frame, struct rt_open_file *file)
{
    char *ub = (char *)FR(1);
    u64 len = FR(2);
    char kbuf[64];
    long r;

    if (rt_fd_is_udp(file))
        return sys_udp_recvfrom(frame, file);
    if (len > sizeof(kbuf))
        len = sizeof(kbuf);
    if (!access_ok(ub, len))
        return -ES_EFAULT;
    r = rt_fd_read_file(file, kbuf, (u32)len);
    if (r <= 0)
        return r;
    if (rt_copy_to_user(ub, kbuf, (u64)r))
        return -ES_EFAULT;
    return r;
}

static long sys_recvfrom(u64 *frame)
{
    struct rt_open_file *file = rt_fd_get(rt_cur->proc, (int)FR(0), NULL);
    long status;

    if (!file)
        return -ES_EBADF;
    status = sys_recvfrom_file(frame, file);
    rt_fd_put(file);
    return status;
}

static long sys_shutdown(u64 *frame)
{
    if (!rt_cur->proc)
        return -ES_EINVAL;
    return rt_fd_shutdown(rt_cur->proc, (int)FR(0), (long)FR(1));
}

void rt_syscall_init(void)
{
    rt_task_pool_init();
    for (u32 i = 0; i < ES_NR_MAX; i++)
        table[i] = sys_ni;
    table[ES_NR_read]    = sys_read;
    table[ES_NR_write]   = sys_write;
    table[ES_NR_getpid]  = sys_getpid;
    table[ES_NR_sysinfo] = sys_sysinfo;
    table[ES_NR_hvc]     = sys_hvc;
    table[ES_NR_demo]    = sys_demo;
    table[ES_NR_exit]       = sys_exit;
    table[ES_NR_mmap]       = sys_mmap;
    table[ES_NR_munmap]     = sys_munmap;
    table[ES_NR_MPROTECT]   = sys_mprotect;
    table[ES_NR_wait4]      = sys_wait4;
    table[ES_NR_fork]       = sys_fork;
    table[ES_NR_exec_setup] = sys_exec_setup;
    table[ES_NR_ch_create]   = sys_ch_create;
    table[ES_NR_ch_destroy]  = sys_ch_destroy;
    table[ES_NR_name_attach] = sys_name_attach;
    table[ES_NR_name_detach] = sys_name_detach;
    table[ES_NR_name_open]   = sys_name_open;
    table[ES_NR_conn_detach] = sys_conn_detach;
    table[ES_NR_msg_send]    = sys_msg_send;
    table[ES_NR_msg_recv]    = sys_msg_recv;
    table[ES_NR_msg_reply]   = sys_msg_reply;
    table[ES_NR_msg_pulse]   = sys_msg_pulse;
    table[ES_NR_fdopen]      = sys_fdopen;
    table[ES_NR_fdclose]     = sys_fdclose;
    table[ES_NR_fdread]      = sys_fdread;
    table[ES_NR_fdwrite]     = sys_fdwrite;
    table[ES_NR_shm_create]  = sys_shm_create;
    table[ES_NR_shm_attach]  = sys_shm_attach;
    table[ES_NR_shm_detach]  = sys_shm_detach;
    table[ES_NR_shm_destroy] = sys_shm_destroy;
    table[ES_NR_mq_open]     = sys_mq_open;
    table[ES_NR_mq_send]     = sys_mq_send;
    table[ES_NR_mq_receive]  = sys_mq_receive;
    table[ES_NR_mq_close]    = sys_mq_close;
    table[ES_NR_mq_unlink]   = sys_mq_unlink;
    table[ES_NR_msg_read]    = sys_msg_read;
    table[ES_NR_pipe]        = sys_pipe;
    table[ES_NR_fdcreate]    = sys_fdcreate;
    table[ES_NR_fdunlink]    = sys_fdunlink;
    table[ES_NR_fddir]       = sys_fddir;
    table[ES_NR_futex]        = sys_futex;
    table[ES_NR_kill]         = sys_kill;
    table[ES_NR_rt_sigaction] = sys_sigaction;
    table[ES_NR_rt_sigreturn] = sys_rt_sigreturn;
    table[ES_NR_rt_sigtimedwait] = sys_sigtimedwait;
    table[ES_NR_rt_sigqueueinfo] = sys_sigqueueinfo;
    table[ES_NR_readv]           = sys_readv;
    table[ES_NR_writev]          = sys_writev;
    table[ES_NR_ioctl]           = sys_ioctl;
    table[ES_NR_exit_group]      = sys_exit;
    table[ES_NR_set_tid_address] = sys_set_tid_address;
    table[ES_NR_rt_sigprocmask]  = sys_rt_sigprocmask;
    table[ES_NR_lseek]           = sys_lseek;
    table[ES_NR_gettid]          = sys_gettid;
    table[ES_NR_clone]           = sys_clone;
    table[ES_NR_dup3]            = sys_dup3;
    table[ES_NR_fcntl]           = sys_fcntl;
    table[ES_NR_openat]          = sys_openat;
    table[ES_NR_close]           = sys_close;
    table[ES_NR_getdents64]      = sys_getdents64;
    table[ES_NR_newfstatat]      = sys_newfstatat;
    table[ES_NR_setuid]          = sys_uid0;
    table[ES_NR_setgid]          = sys_uid0;
    table[ES_NR_clock_gettime]   = sys_clock_gettime;
    table[ES_NR_nanosleep]       = sys_nanosleep;
    table[ES_NR_clock_getres]    = sys_clock_getres;
    table[ES_NR_gettimeofday]    = sys_gettimeofday;
    table[ES_NR_getuid]          = sys_uid0;
    table[ES_NR_geteuid]         = sys_uid0;
    table[ES_NR_getgid]          = sys_uid0;
    table[ES_NR_getegid]         = sys_uid0;
    table[ES_NR_brk]             = sys_brk;
    table[ES_NR_getrandom]       = sys_getrandom;
    table[ES_NR_ppoll]           = sys_ppoll;
    table[ES_NR_cap_drop]        = sys_cap_drop;
    table[ES_NR_cap_get]         = sys_cap_get;
    table[ES_NR_uuid_get]        = sys_uuid_get;
    table[ES_NR_rlimit_self]     = sys_rlimit_self;
    table[ES_NR_sched_setparam]  = sys_sched_setparam;
    table[ES_NR_sched_setscheduler] = sys_sched_setscheduler;
    table[ES_NR_sched_getscheduler] = sys_sched_getscheduler;
    table[ES_NR_sched_getparam]  = sys_sched_getparam;
    table[ES_NR_sched_setaffinity] = sys_sched_setaffinity;
    table[ES_NR_sched_getaffinity] = sys_sched_getaffinity;
    table[ES_NR_sched_yield]      = sys_sched_yield;
    table[ES_NR_sched_get_priority_max] = sys_sched_get_priority_max;
    table[ES_NR_sched_get_priority_min] = sys_sched_get_priority_min;
    table[ES_NR_sched_rr_get_interval] = sys_sched_rr_get_interval;
    table[ES_NR_getcpu]          = sys_getcpu;
    table[ES_NR_setpriority]     = sys_setpriority;
    table[ES_NR_getpriority]     = sys_getpriority;
    table[ES_NR_rt_sigpending]   = sys_rt_sigpending;
    table[ES_NR_rt_sigsuspend]   = sys_rt_sigsuspend;
    table[ES_NR_sigaltstack]     = sys_sigaltstack;
    table[ES_NR_setsid]          = sys_setsid;
    table[ES_NR_getsid]          = sys_getsid;
    table[ES_NR_setpgid]         = sys_setpgid;
    table[ES_NR_getpgid]         = sys_getpgid;
    table[ES_NR_set_robust_list] = sys_set_robust_list;
    table[ES_NR_get_robust_list] = sys_get_robust_list;
    table[ES_NR_uname]           = sys_uname;
    table[ES_NR_timer_create]    = sys_timer_create;
    table[ES_NR_timer_gettime]   = sys_timer_gettime;
    table[ES_NR_timer_getoverrun] = sys_timer_getoverrun;
    table[ES_NR_timer_settime]   = sys_timer_settime;
    table[ES_NR_timer_delete]    = sys_timer_delete;
    table[ES_NR_getitimer]       = sys_getitimer;
    table[ES_NR_setitimer]       = sys_setitimer;
    table[ES_NR_socket]          = sys_socket;
    table[ES_NR_bind]            = sys_bind;
    table[ES_NR_listen]          = sys_listen;
    table[ES_NR_accept]          = sys_accept;
    table[ES_NR_connect]          = sys_connect;
    table[ES_NR_sendto]          = sys_sendto;
    table[ES_NR_recvfrom]        = sys_recvfrom;
    table[ES_NR_shutdown]        = sys_shutdown;
}

void rt_syscall_dispatch(u64 *frame)
{
    u64 nr = FR(8);
    long r = (nr < ES_NR_MAX) ? (long)table[nr](frame)
                              : -(long)ES_ENOSYS;

    if (r == ES_ERESTARTSYS) {
        /*
         * Rewind ELR to the SVC and preserve x0. Sigreturn will retry the
         * call with its original arguments.
         */
        frame[0] -= 4;
    } else {
        FR(0) = (u64)r;
    }
    {
        int term = rt_sig_deliver(frame);

        if (term) {
            frame[2] = (u64)(long)term;
            rt_crash_record(rt_cur->proc, frame, 0, 0, 0,
                            (u32)term);
            sys_exit(frame);
            __builtin_unreachable();
        }
    }
}

void rt_el0_fault(u64 *frame)
{
    u64 esr, far;

    __asm__ volatile("mrs %0, esr_el1" : "=r"(esr));
    __asm__ volatile("mrs %0, far_el1" : "=r"(far));
    if ((esr >> 26) == 0x07) {
        rt_fp_trap_cur();
        return;
    }
    /*
     * Retry translation faults after mapping the page. Permission faults
     * remain fatal.
     */
    {
        u32 fsc = (u32)(esr & 0x3Fu);

        if (fsc >= 0x04 && fsc <= 0x07 && rt_pfault(far, esr) == 0)
            return;
    }
    if (rt_cur->proc)
        rt_puts_u64("EL0 fault: pid=", (u64)rt_cur->proc->pid, "\n");
    rt_puts_hex("EL0 fault: esr=0x", esr, "\n");
    rt_puts_hex("EL0 fault: elr=0x", frame[0], "\n");
    rt_puts_hex("EL0 fault: far=0x", far, "\n");
    rt_crash_record(rt_cur->proc, frame, esr, frame[0], far, 139u);
    frame[2] = 139;
    sys_exit(frame);
    __builtin_unreachable();
}
