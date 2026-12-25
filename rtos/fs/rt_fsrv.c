/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "include/rt_fsrv_int.h"

#define SRV_TICKS       100u
#define CLOSE_TICKS     50u    /* narrower timeout for metadata requests */

void fd_zero(void *dst, u32 n)
{
    char *d = dst;

    while (n--)
        *d++ = 0;
}

static struct srv_ocb ocbs[SRV_OCB_MAX];

int rt_srv_ocb_alloc(u32 node)
{
    u32 i;

    for (i = 0; i < SRV_OCB_MAX; i++) {
        if (!ocbs[i].used) {
            ocbs[i].used = 1;
            ocbs[i].refcnt = 1;
            ocbs[i].node = node;
            ocbs[i].off = 0;
            return (int)i + 1;
        }
    }
    return -12;
}

struct srv_ocb *rt_srv_ocb_get(int id)
{
    if (id <= 0 || (u32)id > SRV_OCB_MAX || !ocbs[id - 1].used)
        return NULL;
    return &ocbs[id - 1];
}

int rt_srv_ocb_ref(int id)
{
    struct srv_ocb *o = rt_srv_ocb_get(id);

    if (!o)
        return -22;
    o->refcnt++;
    return 0;
}

int rt_srv_ocb_release(int id)
{
    struct srv_ocb *o = rt_srv_ocb_get(id);

    if (!o)
        return -22;
    if (--o->refcnt == 0)
        o->used = 0;
    return 0;
}

bool rt_srv_ocb_in_use(u32 node)
{
    u32 i;

    for (i = 0; i < SRV_OCB_MAX; i++)
        if (ocbs[i].used && ocbs[i].node == node)
            return true;
    return false;
}

void rt_fdsrv_run(const char *path, rt_fd_handler handle, u64 timeout,
                  void (*idle)(void))
{
    int chid = rt_msg_ch_create(0);

    if (chid <= 0)
        return;
    if (rt_msg_name_attach(path, chid) != 0) {
        rt_msg_ch_destroy(chid);
        return;
    }
    for (;;) {
        struct rt_fdreq req;
        struct rt_recvinfo ri;

        if (rt_msg_recv(chid, &req, sizeof(req), timeout, &ri) != 0) {
            if (idle)
                idle();
            continue;
        }
        if (!ri.rcvid)
            continue;
        if (ri.len != sizeof(req)) {
            rt_msg_reply(chid, ri.rcvid, NULL, 0, -ES_EINVAL);
            continue;
        }
        handle(chid, ri, req);
    }
}


static int fd_open_request(struct rt_proc *p, const char *path, u32 op,
                           bool console, u32 req_rsv, bool append,
                           bool cloexec, bool *is_dir_out);

static void fd_copy_path(char *dst, const char *src, u32 cap)
{
    u32 i;

    if (!cap)
        return;
    for (i = 0; i + 1 < cap && src[i]; i++)
        dst[i] = src[i];
    dst[i] = '\0';
}

static bool fd_is_proc_dir(const char *path)
{
    return path[0] == '/' && path[1] == 'p' && path[2] == 'r' &&
           path[3] == 'o' && path[4] == 'c' &&
           (path[5] == '\0' || (path[5] == '/' && path[6] == '\0'));
}

static int fd_route_open(const char *path)
{
    int coid = rt_msg_name_prefix_open(path);

    if (coid < 0)
        coid = rt_msg_name_open("/dev/ramfs");
    return coid;
}

static void srv_pm(void *arg)
{
    rt_task_t *shell = arg;
    struct rt_proc *p = shell ? shell->proc : NULL;
    int i;

    if (!p)
        rt_panic("pm: missing shell process", 0);
    for (i = 0; i < 3; i++) {
        int tries = 0;
        int fd = -2;

        while (tries++ < 20) {
            fd = fd_open_request(p, "/dev/tty", RT_FDOP_OPEN, true,
                                 0, false, false, NULL);
            if (fd >= 0)
                break;
            rt_sleep_ticks(1);
        }
        if (fd != i)
            rt_panic("pm: stdio bind failed", (u32)i);
    }
    rt_puts_u64("srv: pm bound stdio, ramfs files=", (u64)rt_ramfs_node_count(), "\n");
    rt_ready_push(shell);
}

/*
 * The FD table owns one reference for each occupied slot. A task pin protects
 * its snapshot before and after IPC. An admitted IPC request owns an
 * additional reference until reply or confirmed queue removal.
 */
static unsigned long open_files_lock;
static struct rt_open_file open_files[RT_OPEN_FILE_MAX];

static bool fd_valid(int fd)
{
    return fd >= 0 && (u32)fd < RT_FD_MAX;
}

static struct rt_fd *fd_lookup(struct rt_proc *p, int fd)
{
    if (!fd_valid(fd) || !p->fds[fd].file || p->fds[fd].reserved)
        return NULL;
    return &p->fds[fd];
}

static void fd_pin(struct rt_open_file *file)
{
    u32 i;

    for (i = 0; i < 2; i++) {
        if (!rt_cur->fd_pins[i]) {
            rt_cur->fd_pins[i] = file;
            return;
        }
    }
    rt_panic("FD pin overflow", i);
}

void rt_open_file_get(struct rt_open_file *file)
{
    u64 d;

    if (!file)
        return;
    d = rt_spin_lock(&open_files_lock);
    file->refs++;
    rt_spin_unlock(&open_files_lock, d);
}

void rt_open_file_closed(struct rt_open_file *file, long status)
{
    u64 d;

    if (status < 0) {
        /*
         * The server may still own this OCB. Keep its connection and report
         * the failure once; a second CLOSE could hit a new OCB.
         */
        rt_puts_u64("fd: final close failed, coid=", (u64)file->coid, "");
        rt_puts_u64(" ocb=", file->ocb, "");
        rt_puts_u64(" status=", (u64)status, "\n");
        return;
    }
    if (file->coid > 0)
        rt_msg_conn_detach(file->coid);
    d = rt_spin_lock(&open_files_lock);
    file->allocated = false;
    rt_spin_unlock(&open_files_lock, d);
}

/*
 * IRQs stay masked until the final reference is freed or transferred to its
 * reserved CLOSE message, including when the caller will wait.
 */
static long open_file_put(struct rt_open_file *file, bool wait, u64 daif)
{
    if (file) {
        u64 d = rt_spin_lock(&open_files_lock);
        bool last = --file->refs == 0;

        rt_spin_unlock(&open_files_lock, d);
        if (last) {
            if (file->opened)
                return rt_msg_close_fd(file, (u32)(file - open_files), wait, daif);
            rt_open_file_closed(file, 0);
        }
    }
    rt_daif_load(daif);
    return 0;
}

void rt_open_file_put(struct rt_open_file *file)
{
    if (file)
        open_file_put(file, false, rt_daif_save());
}

void rt_fd_put(struct rt_open_file *file)
{
    u64 d = rt_daif_save();
    u32 i;

    for (i = 0; i < 2; i++) {
        if (rt_cur->fd_pins[i] == file) {
            rt_cur->fd_pins[i] = NULL;
            open_file_put(file, false, d);
            return;
        }
    }
    rt_panic("missing FD pin", i);
}

void rt_fd_abandon_task(rt_task_t *task)
{
    u32 i;

    for (i = 0; i < 2; i++) {
        struct rt_open_file *file = task->fd_pins[i];

        task->fd_pins[i] = NULL;
        rt_open_file_put(file);
    }
}

static struct rt_open_file *fd_get(struct rt_proc *p, int fd,
                                   struct rt_fd *snapshot, bool *console)
{
    struct rt_open_file *file = NULL;
    struct rt_fd *slot;
    u64 d;

    if (console)
        *console = false;
    if (!p || !fd_valid(fd))
        return NULL;
    d = rt_spin_lock(&p->fd_lock);
    slot = fd_lookup(p, fd);
    if (slot) {
        if (snapshot)
            *snapshot = *slot;
        file = slot->file;
        rt_open_file_get(file);
        fd_pin(file);
    }
    if (console && fd < 3)
        *console = file ? file->console : p->fds[fd].generation == 0;
    rt_spin_unlock(&p->fd_lock, d);
    return file;
}

struct rt_open_file *rt_fd_get(struct rt_proc *p, int fd, struct rt_fd *snapshot)
{
    return fd_get(p, fd, snapshot, NULL);
}

struct rt_open_file *rt_fd_get_stdio(struct rt_proc *p, int fd, bool *console)
{
    return fd_get(p, fd, NULL, console);
}

static int fd_reserve(struct rt_proc *p, u32 count, int fd[],
                      struct rt_open_file *files[])
{
    u64 d, pool_daif;
    u32 i, free = 0;
    int status = -24;

    if (!p)
        return -22;
    d = rt_spin_lock(&p->fd_lock);
    for (i = 0; i < RT_FD_MAX; i++) {
        if (!p->fds[i].file) {
            if (free < count)
                fd[free] = (int)i;
            free++;
        }
    }
    if (free < count || RT_FD_MAX - free + count > p->max_fd)
        goto out;

    status = -12;
    free = 0;
    pool_daif = rt_spin_lock(&open_files_lock);
    for (i = 0; i < RT_OPEN_FILE_MAX && free < count; i++)
        if (!open_files[i].allocated)
            files[free++] = &open_files[i];
    if (free == count) {
        for (i = 0; i < count; i++) {
            struct rt_fd *slot = &p->fds[fd[i]];

            *files[i] = (struct rt_open_file){ .refs = 2, .allocated = true };
            slot->file = files[i];
            slot->reserved = true;
            slot->dircur = 0;
            slot->cloexec = 0;
            fd_pin(files[i]);
        }
        status = 0;
    }
    rt_spin_unlock(&open_files_lock, pool_daif);
out:
    rt_spin_unlock(&p->fd_lock, d);
    return status;
}

int rt_fd_reserve(struct rt_proc *p, struct rt_open_file **file)
{
    int fd, status = fd_reserve(p, 1, &fd, file);

    return status < 0 ? status : fd;
}

int rt_fd_reserve_pair(struct rt_proc *p, int fd[2], struct rt_open_file *files[2])
{
    return fd_reserve(p, 2, fd, files);
}

static void fd_publish(struct rt_proc *p, u32 count, const int fd[],
                       struct rt_open_file *const files[])
{
    u64 d = rt_spin_lock(&p->fd_lock);
    u32 i;

    for (i = 0; i < count; i++) {
        p->fds[fd[i]].generation++;
        p->fds[fd[i]].reserved = false;
    }
    rt_spin_unlock(&p->fd_lock, d);
    for (i = 0; i < count; i++)
        rt_fd_put(files[i]);
}

void rt_fd_publish(struct rt_proc *p, int fd, struct rt_open_file *file)
{
    fd_publish(p, 1, &fd, &file);
}

void rt_fd_publish_pair(struct rt_proc *p, const int fd[2],
                        struct rt_open_file *const files[2])
{
    fd_publish(p, 2, fd, files);
}

void rt_fd_cancel(struct rt_proc *p, int fd, struct rt_open_file *file)
{
    u64 d = rt_spin_lock(&p->fd_lock);

    p->fds[fd].file = NULL;
    rt_spin_unlock(&p->fd_lock, rt_daif_save());
    rt_open_file_put(file);
    rt_fd_put(file);
    rt_daif_load(d);
}

static void fd_drop_selected(struct rt_proc *p, bool cloexec)
{
    struct rt_open_file *files[RT_FD_MAX];
    u64 d = rt_spin_lock(&p->fd_lock);
    u32 i, count = 0;

    for (i = 0; i < RT_FD_MAX; i++) {
        struct rt_fd *slot = &p->fds[i];

        if (slot->file && (!cloexec || (!slot->reserved && slot->cloexec))) {
            files[count++] = slot->file;
            slot->file = NULL;
        }
    }
    rt_spin_unlock(&p->fd_lock, rt_daif_save());
    for (i = 0; i < count; i++)
        rt_open_file_put(files[i]);
    rt_daif_load(d);
}

void rt_fd_close_all(struct rt_proc *p)
{
    fd_drop_selected(p, false);
}

void rt_fd_close_exec(struct rt_proc *p)
{
    fd_drop_selected(p, true);
}

long rt_fd_cloexec(struct rt_proc *p, int fd, long op, u64 flags)
{
    struct rt_fd *slot;
    long ret = -ES_EBADF;
    u64 d;

    if (!p)
        return ret;
    d = rt_spin_lock(&p->fd_lock);
    if (op == ES_F_DUPFD || op == ES_F_DUPFD_CLOEXEC) {
        u32 i, used = 0;

        if (flags >= RT_FD_MAX) {
            ret = -ES_EINVAL;
            goto out;
        }
        slot = fd_lookup(p, fd);
        if (!slot)
            goto out;
        for (i = 0; i < RT_FD_MAX; i++)
            if (p->fds[i].file)
                used++;
        if (used >= p->max_fd) {
            ret = -ES_EMFILE;
            goto out;
        }
        for (i = (u32)flags; i < RT_FD_MAX; i++) {
            if (!p->fds[i].file) {
                u64 gen = p->fds[i].generation + 1;

                rt_open_file_get(slot->file);
                p->fds[i] = *slot;
                p->fds[i].generation = gen;
                p->fds[i].reserved = false;
                p->fds[i].cloexec = op == ES_F_DUPFD_CLOEXEC ? FD_CLOEXEC : 0;
                ret = (long)i;
                goto out;
            }
        }
        ret = -ES_EMFILE;
        goto out;
    }
    slot = fd_lookup(p, fd);
    if (!slot)
        goto out;
    switch (op) {
    case ES_F_GETFD:
        ret = (long)slot->cloexec;
        break;
    case ES_F_SETFD:
        slot->cloexec = (u32)(flags & FD_CLOEXEC);
        ret = 0;
        break;
    case ES_F_GETFL:
        ret = slot->file->append ? (long)ES_O_APPEND : 0;
        break;
    case ES_F_SETFL:
        slot->file->append = (flags & ES_O_APPEND) != 0;
        ret = 0;
        break;
    default:
        ret = -ES_EINVAL;
        break;
    }
out:
    rt_spin_unlock(&p->fd_lock, d);
    return ret;
}

void rt_fd_lower_limit(struct rt_proc *p, u32 limit)
{
    u64 d = rt_spin_lock(&p->fd_lock);

    if (limit && limit < p->max_fd)
        p->max_fd = limit;
    rt_spin_unlock(&p->fd_lock, d);
}

static int vfs_check(struct rt_proc *p)
{
    return p && (p->caps & CAP_VFS);
}

static int fd_open_request(struct rt_proc *p, const char *path, u32 op,
                           bool console, u32 req_rsv, bool append,
                           bool cloexec, bool *is_dir_out)
{
    struct rt_open_file *file;
    struct rt_fdreq req;
    int fd, status;
    u32 i;
    u64 d;

    if (!p)
        return -ES_EINVAL;
    if (!vfs_check(p) || (rt_ramfs_is_core_path(path) && (p->caps & CAP_USER) != CAP_USER))
        return -ES_EPERM;
    fd = rt_fd_reserve(p, &file);
    if (fd < 0)
        return fd;
    file->console = console;
    file->append = append;
    fd_copy_path(file->path, path, sizeof(file->path));

    d = rt_daif_save();
    if (op == RT_FDOP_OPEN) {
        status = fd_route_open(path);
    } else {
        int pref = rt_msg_name_prefix_open(path);

        if (pref >= 0) {
            rt_msg_conn_detach(pref);
            status = -ES_EROFS;
        } else {
            status = rt_msg_name_open("/dev/ramfs");
        }
    }
    if (status > 0)
        file->coid = status;
    rt_daif_load(d);

    if (status > 0) {
        fd_zero(&req, sizeof(req));
        req.op = op;
        req.rsv = req_rsv;
        for (i = 0; i + 1 < RT_FD_DATA && path[i]; i++)
            req.data[i] = path[i];
        status = (int)rt_msg_send_fd(NULL, file, &req, NULL, 0, SRV_TICKS);
    }
    if (status < 0) {
        rt_fd_cancel(p, fd, file);
        return status;
    }
    file->is_dir = op == RT_FDOP_OPEN &&
        ((file->ocb >= RT_RAMFS_DIR_TAG && file->ocb < RT_UDP_OCB) ||
         fd_is_proc_dir(path));
    if (is_dir_out)
        *is_dir_out = file->is_dir;
    if (cloexec) {
        d = rt_spin_lock(&p->fd_lock);
        p->fds[fd].cloexec = FD_CLOEXEC;
        rt_spin_unlock(&p->fd_lock, d);
    }
    rt_fd_publish(p, fd, file);
    return fd;
}

int rt_fd_open(struct rt_proc *p, const char *kpath)
{
    return fd_open_request(p, kpath, RT_FDOP_OPEN, false, 0, false, false, NULL);
}

int rt_fd_open_flags(struct rt_proc *p, const char *kpath, u32 flags,
                     bool *is_dir_out)
{
    return fd_open_request(p, kpath, RT_FDOP_OPEN, false, 0,
                           (flags & ES_O_APPEND) != 0,
                           (flags & ES_O_CLOEXEC) != 0, is_dir_out);
}

int rt_fd_create_flags(struct rt_proc *p, const char *kpath, u32 flags,
                       bool strict_parent)
{
    return fd_open_request(p, kpath, RT_FDOP_CREATE, false,
                           strict_parent ? RT_FDCREATE_STRICT_PARENT : 0u,
                           (flags & ES_O_APPEND) != 0,
                           (flags & ES_O_CLOEXEC) != 0, NULL);
}

long rt_fd_read_file(struct rt_open_file *file, char *kbuf, u32 len)
{
    struct rt_fdreq req;
    long status;

    fd_zero(&req, sizeof(req));
    req.op = RT_FDOP_READ;
    req.ocb = file->ocb;
    if (len > RT_FD_RDATA)
        len = RT_FD_RDATA;
    req.a = len;
    status = rt_msg_send_fd(file, NULL, &req, kbuf, len, SRV_TICKS);
    return status > (long)len ? (long)len : status;
}

long rt_fd_read(struct rt_proc *p, int fd, char *kbuf, u32 len)
{
    struct rt_open_file *file = rt_fd_get(p, fd, NULL);
    long status;

    if (!file)
        return -9;
    status = rt_fd_read_file(file, kbuf, len);
    rt_fd_put(file);
    return status;
}

long rt_fd_write_file(struct rt_open_file *file, const char *kbuf, u32 len)
{
    struct rt_fdreq req;
    long status;
    u32 i;

    fd_zero(&req, sizeof(req));
    req.op = RT_FDOP_WRITE;
    req.ocb = file->ocb;
    req.rsv = file->append ? RT_FDWRITE_APPEND : 0u;
    if (len > RT_FD_DATA)
        len = RT_FD_DATA;
    req.a = len;
    for (i = 0; i < len; i++)
        req.data[i] = kbuf[i];
    status = rt_msg_send_fd(file, NULL, &req, NULL, 0, SRV_TICKS);
    return status > (long)len ? (long)len : status;
}

long rt_fd_write(struct rt_proc *p, int fd, const char *kbuf, u32 len)
{
    struct rt_open_file *file = rt_fd_get(p, fd, NULL);
    long status;

    if (!file)
        return -9;
    status = rt_fd_write_file(file, kbuf, len);
    rt_fd_put(file);
    return status;
}

long rt_fd_ramfs_mmap_page(struct rt_proc *p, int fd, u32 file_off,
                           u64 dst_pa, bool check_eof)
{
    struct rt_open_file *file = rt_fd_get(p, fd, NULL);
    struct rt_fdreq req;
    long status;
    u32 i;

    if (!file)
        return -ES_EBADF;
    if (file->console) {
        rt_fd_put(file);
        return -ES_EINVAL;
    }
    fd_zero(&req, sizeof(req));
    req.op = RT_FDOP_MMAP_PAGE;
    req.a = file_off;
    req.ocb = file->ocb;
    req.rsv = check_eof ? 1u : 0u;
    for (i = 0; i < 8; i++)
        req.data[i] = (char)((dst_pa >> (i * 8)) & 0xFFu);
    status = rt_msg_send_fd(file, NULL, &req, NULL, 0, SRV_TICKS);
    rt_fd_put(file);
    return status;
}

static long fd_seek_impl(struct rt_proc *p, int fd, u64 off, u32 whence)
{
    struct rt_open_file *file = rt_fd_get(p, fd, NULL);
    struct rt_fdreq req;
    long status;

    if (!file)
        return -9;
    fd_zero(&req, sizeof(req));
    req.op = RT_FDOP_SEEK;
    req.a = (u32)off;
    req.rsv = whence;
    req.ocb = file->ocb;
    status = rt_msg_send_fd(file, NULL, &req, NULL, 0, SRV_TICKS);
    rt_fd_put(file);
    return status;
}

long rt_fd_seek(struct rt_proc *p, int fd, u32 off)
{
    return fd_seek_impl(p, fd, off, 0u);
}

int rt_fd_seek_whence(struct rt_proc *p, int fd, u64 off, u32 whence)
{
    return (int)fd_seek_impl(p, fd, off, whence);
}

long rt_fd_create(struct rt_proc *p, const char *kpath)
{
    return fd_open_request(p, kpath, RT_FDOP_CREATE, false, 0, false, false, NULL);
}

long rt_fd_mkdir(struct rt_proc *p, const char *kpath)
{
    struct rt_fdreq req;
    int coid, r;
    u32 i;

    if (!p || !kpath)
        return -ES_EINVAL;
    if (!vfs_check(p) || (rt_ramfs_is_core_path(kpath) && (p->caps & CAP_USER) != CAP_USER))
        return -ES_EPERM;
    coid = fd_route_open(kpath);
    if (coid < 0)
        return coid;
    fd_zero(&req, sizeof(req));
    req.op = RT_FDOP_MKDIR;
    for (i = 0; i + 1 < RT_FD_DATA && kpath[i]; i++)
        req.data[i] = kpath[i];
    req.data[i] = '\0';
    r = (int)rt_msg_send(coid, &req, sizeof(req), NULL, 0, CLOSE_TICKS);
    rt_msg_conn_detach(coid);
    return r;
}

long rt_fd_unlink_flags(struct rt_proc *p, const char *kpath, u32 flags)
{
    struct rt_fdreq req;
    int coid, r;
    u32 i;

    if (!p || !kpath)
        return -ES_EINVAL;
    if (!vfs_check(p) || (rt_ramfs_is_core_path(kpath) && (p->caps & CAP_USER) != CAP_USER))
        return -ES_EPERM;
    coid = fd_route_open(kpath);
    if (coid < 0)
        return coid;
    fd_zero(&req, sizeof(req));
    req.op = RT_FDOP_UNLINK;
    req.rsv = (flags & ES_AT_REMOVEDIR) ? RT_FDUNLINK_DIR : 0u;
    for (i = 0; i + 1 < RT_FD_DATA && kpath[i]; i++)
        req.data[i] = kpath[i];
    req.data[i] = '\0';
    r = (int)rt_msg_send(coid, &req, sizeof(req), NULL, 0, CLOSE_TICKS);
    rt_msg_conn_detach(coid);
    return r;
}

long rt_fd_unlink(struct rt_proc *p, const char *kpath)
{
    return rt_fd_unlink_flags(p, kpath, 0u);
}

long rt_fd_rename(struct rt_proc *p, const char *oldpath,
                  const char *newpath, u32 flags)
{
    struct rt_fdrename rreq;
    int coid, pref;
    long r;

    if (!p || !oldpath || !newpath)
        return -ES_EINVAL;
    if (!vfs_check(p) ||
        ((rt_ramfs_is_core_path(oldpath) || rt_ramfs_is_core_path(newpath)) &&
         (p->caps & CAP_USER) != CAP_USER))
        return -ES_EPERM;
    pref = rt_msg_name_prefix_open(oldpath);
    if (pref >= 0) {
        rt_msg_conn_detach(pref);
        return -ES_EXDEV;
    }
    pref = rt_msg_name_prefix_open(newpath);
    if (pref >= 0) {
        rt_msg_conn_detach(pref);
        return -ES_EXDEV;
    }
    coid = rt_msg_name_open("/dev/ramfs");
    if (coid < 0)
        return coid;
    fd_zero(&rreq, sizeof(rreq));
    rreq.req.op = RT_FDOP_RENAME;
    rreq.req.a = flags;
    fd_copy_path(rreq.req.data, oldpath, RT_FD_DATA);
    fd_copy_path(rreq.dst, newpath, RT_FD_DATA);
    r = rt_msg_send(coid, &rreq, sizeof(rreq), NULL, 0, CLOSE_TICKS);
    rt_msg_conn_detach(coid);
    return r;
}

long rt_fd_truncate(struct rt_proc *p, int fd, u32 length)
{
    struct rt_open_file *file;
    struct rt_fdreq req;
    long status;

    if (!vfs_check(p))
        return -ES_EPERM;
    file = rt_fd_get(p, fd, NULL);
    if (!file)
        return -ES_EBADF;
    if (file->console || file->kind != RT_FILE_REGULAR) {
        rt_fd_put(file);
        return -ES_EINVAL;
    }
    if (file->is_dir) {
        rt_fd_put(file);
        return -ES_EISDIR;
    }
    fd_zero(&req, sizeof(req));
    req.op = RT_FDOP_TRUNCATE;
    req.ocb = file->ocb;
    req.a = length;
    status = rt_msg_send_fd(file, NULL, &req, NULL, 0, SRV_TICKS);
    rt_fd_put(file);
    return status;
}

long rt_fd_dir(struct rt_proc *p, int index, char *kpath, u32 len)
{
    struct rt_fdreq req;
    struct rt_recvinfo ri;
    long r;
    int coid;

    if (!p || !kpath || !len)
        return -22;
    if (!vfs_check(p))
        return -1;
    coid = rt_msg_name_open("/dev/ramfs");
    if (coid < 0)
        return coid;
    fd_zero(&req, sizeof(req));
    req.op = RT_FDOP_READDIR;
    req.a = (u32)index;
    r = rt_msg_send(coid, &req, sizeof(req), kpath, len, SRV_TICKS);
    rt_msg_conn_detach(coid);
    if (r <= 0)
        return r;
    (void)ri;
    {
        u32 j;

        for (j = 1; j < len && kpath[j]; j++)
            kpath[j - 1] = kpath[j];
        kpath[j - 1] = '\0';
    }
    return r;
}

long rt_fd_poll(struct rt_proc *p, int fd)
{
    struct rt_open_file *file = rt_fd_get(p, fd, NULL);
    struct rt_fdreq req;
    long status;

    if (!file)
        return -9;
    fd_zero(&req, sizeof(req));
    req.op = RT_FDOP_POLL;
    req.ocb = file->ocb;
    status = rt_msg_send_fd(file, NULL, &req, NULL, 0, SRV_TICKS);
    rt_fd_put(file);
    return status;
}

int rt_fd_close(struct rt_proc *p, int fd)
{
    struct rt_open_file *file;
    struct rt_fd *slot;
    u64 d;

    if (!p)
        return -9;
    d = rt_spin_lock(&p->fd_lock);
    slot = fd_lookup(p, fd);
    if (!slot) {
        rt_spin_unlock(&p->fd_lock, d);
        return -9;
    }
    file = slot->file;
    slot->file = NULL;
    rt_spin_unlock(&p->fd_lock, rt_daif_save());
    return (int)open_file_put(file, true, d);
}

void rt_fd_fork(struct rt_proc *pp, struct rt_proc *cp)
{
    u64 d = rt_spin_lock(&pp->fd_lock);
    u32 i;

    /* The child is still private. Share the open descriptions locally. */
    cp->max_fd = pp->max_fd;
    cp->umask = pp->umask;
    fd_copy_path(cp->cwd, pp->cwd, sizeof(cp->cwd));
    for (i = 0; i < RT_FD_MAX; i++) {
        if (pp->fds[i].reserved)
            continue;
        cp->fds[i] = pp->fds[i];
        rt_open_file_get(cp->fds[i].file);
    }
    rt_spin_unlock(&pp->fd_lock, d);
}

long rt_fd_getdents64(struct rt_proc *p, int fd, char *ubuf, u32 len)
{
    struct rt_fdreq req;
    char kname[RT_FD_RDATA];
    struct rt_fd snapshot;
    struct rt_open_file *file;
    u64 d;
    long r;
    u32 nl = 0, reclen, i;
    struct {
        u64 ino;
        long off;
        u16 reclen;
        u8 type;
        char name[RT_FD_RDATA];
    } de;

    file = rt_fd_get(p, fd, &snapshot);
    if (!file)
        return -9;
    if (!vfs_check(p)) {
        r = -1;
        goto out;
    }
    fd_zero(&req, sizeof(req));
    req.op = RT_FDOP_READDIR;
    req.ocb = file->ocb;
    req.a = snapshot.dircur;
    fd_zero(kname, sizeof(kname));
    r = rt_msg_send_fd(file, NULL, &req, kname, sizeof(kname),
                    SRV_TICKS);
    if (r <= 0)
        goto out;
    for (i = 1; i < sizeof(kname) && kname[i]; i++)
        nl++;
    reclen = (19u + nl + 1u + 7u) & ~7u;
    if (reclen > len) {
        r = -22;
        goto out;
    }
    for (i = 0; i < sizeof(de); i++)
        ((char *)&de)[i] = 0;
    de.ino = snapshot.dircur + 1;
    de.off = r;
    de.reclen = (u16)reclen;
    de.type = (u8)kname[0];
    for (i = 0; i < nl; i++)
        de.name[i] = kname[1 + i];
    /* sys_getdents64 bounds-checks ubuf. Keep the cursor on copy failure. */
    if (rt_copy_to_user(ubuf, &de, reclen)) {
        r = -ES_EFAULT;
        goto out;
    }
    d = rt_spin_lock(&p->fd_lock);
    if (p->fds[fd].generation == snapshot.generation &&
        p->fds[fd].file == file && !p->fds[fd].reserved)
        p->fds[fd].dircur = (u32)r;
    rt_spin_unlock(&p->fd_lock, d);
    r = reclen;
out:
    rt_fd_put(file);
    return r;
}

long rt_fd_fstatat(struct rt_proc *p, const char *kpath, u32 *mode,
                   u32 *size)
{
    struct rt_fdreq req;
    int coid;
    long r;
    u32 i;

    if (!p || !kpath)
        return -22;
    if (!vfs_check(p))
        return -1;
    coid = fd_route_open(kpath);
    if (coid < 0)
        return coid;
    fd_zero(&req, sizeof(req));
    req.op = RT_FDOP_STAT;
    for (i = 0; i + 1 < RT_FD_DATA && kpath[i]; i++)
        req.data[i] = kpath[i];
    req.data[i] = '\0';
    r = rt_msg_send(coid, &req, sizeof(req), NULL, 0, SRV_TICKS);
    rt_msg_conn_detach(coid);
    if (r < 0)
        return r;
    if (mode)
        *mode = (u32)((u64)r >> 32);
    if (size)
        *size = (u32)r;
    return 0;
}

long rt_fd_fstat(struct rt_proc *p, int fd, u32 *mode, u32 *size,
                 char *path_out, u32 path_cap)
{
    struct rt_open_file *file;
    struct rt_fdreq req;
    bool console;
    long r;

    if (!p)
        return -ES_EINVAL;
    file = rt_fd_get_stdio(p, fd, &console);
    if (!file && !console)
        return -ES_EBADF;
    if (path_out && path_cap)
        path_out[0] = '\0';
    if (!file || file->console) {
        if (file)
            rt_fd_put(file);
        if (mode)
            *mode = 0x2190u;
        if (size)
            *size = 0;
        return 0;
    }
    if (path_out && path_cap)
        fd_copy_path(path_out, file->path, path_cap);
    fd_zero(&req, sizeof(req));
    req.op = RT_FDOP_FSTAT;
    req.ocb = file->ocb;
    r = rt_msg_send_fd(file, NULL, &req, NULL, 0, SRV_TICKS);
    rt_fd_put(file);
    if (r < 0)
        return r;
    if (mode)
        *mode = (u32)((u64)r >> 32);
    if (size)
        *size = (u32)r;
    return 0;
}

long rt_fd_dup3(struct rt_proc *p, int oldfd, int newfd, u64 flags)
{
    struct rt_open_file *replaced = NULL;
    struct rt_fd *old, *target;
    long status = -ES_EBADF;
    u64 d, generation;

    if (flags & ~ES_O_CLOEXEC)
        return -ES_EINVAL;
    if (!p || !fd_valid(newfd))
        return status;
    d = rt_spin_lock(&p->fd_lock);
    old = fd_lookup(p, oldfd);
    target = &p->fds[newfd];
    if (!old)
        goto out;
    if (newfd == oldfd) {
        status = newfd;
        goto out;
    }
    if (target->file && target->reserved) {
        status = -ES_EBUSY;             /* a concurrent open owns this number */
        goto out;
    }
    generation = target->generation + 1;
    replaced = target->file;
    rt_open_file_get(old->file);
    *target = *old;
    target->generation = generation;
    target->cloexec = (flags & ES_O_CLOEXEC) ? FD_CLOEXEC : 0;
    status = newfd;
out:
    rt_spin_unlock(&p->fd_lock, rt_daif_save());
    rt_open_file_put(replaced);
    rt_daif_load(d);
    return status;
}

void rt_srv_boot(rt_task_t *shell)
{
    if (!rt_task_create("ttysrv", rt_srv_tty, NULL, 8))
        rt_puts("srv: ttysrv spawn failed\n");
    if (!rt_task_create("ramfs", rt_srv_ramfs, NULL, 8))
        rt_puts("srv: ramfs spawn failed\n");
    if (!rt_task_create("pm", srv_pm, shell, 8))
        rt_panic("boot: pm spawn failed", 0);
    rt_pipe_boot();
    rt_blk_srv_boot();
    rt_rng_boot();
    rt_procfs_boot();
    rt_slog_boot();
    rt_sock_boot();
}
