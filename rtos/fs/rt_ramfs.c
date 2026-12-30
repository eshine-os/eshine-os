/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "include/rt_cpio.h"
#include "include/rt_fsrv_int.h"

extern const char rt_ramfs_start[];
extern const char rt_ramfs_end[];

#define RF_NODE_MAX  64u
#define RF_TOTAL_MAX (RF_NODE_MAX + RT_PROC_MAX)

struct rf_node {
    char path[RT_FD_DATA];
    u32 off;
    u32 size;
    u32 cow;
    u8 is_dir;
};

static struct rf_node rf_nodes[RF_TOTAL_MAX];
static u8 core_files[RT_PROC_MAX][RT_CORE_BYTES];
static u32 core_count;
static u32 rf_nnode;

static u32 rf_strlen(const char *s)
{
    u32 n = 0;

    while (n < RT_FD_DATA && s[n])
        n++;
    return n;
}

static bool rf_streq(const char *a, const char *b)
{
    u32 i;

    for (i = 0; i < RT_FD_DATA; i++) {
        if (a[i] != b[i])
            return false;
        if (a[i] == '\0')
            return true;
    }
    return false;
}

static void rf_strcpy(char *dst, const char *src)
{
    u32 i;

    for (i = 0; i + 1 < RT_FD_DATA && src[i]; i++)
        dst[i] = src[i];
    dst[i] = '\0';
}

static u32 rf_trim(char *dst, const char *src)
{
    u32 n = 0;

    while (n + 1 < RT_FD_DATA && src[n]) {
        dst[n] = src[n];
        n++;
    }
    dst[n] = '\0';
    while (n > 1u && dst[n - 1u] == '/')
        dst[--n] = '\0';
    return n;
}

int rt_ramfs_is_core_path(const char *path)
{
    const char prefix[] = "/var/core/core.";

    for (u32 i = 0; i < sizeof(prefix) - 1; i++)
        if (path[i] != prefix[i])
            return 0;
    return 1;
}

u32 rt_ramfs_node_count(void)
{
    return rf_nnode + core_count;
}

static u32 rf_align4(u32 x)
{
    return (x + 3u) & ~3u;
}

static int rf_find(const char *path)
{
    u32 i;

    for (i = 0; i < RF_TOTAL_MAX; i++) {
        if (!rf_nodes[i].path[0])
            continue;
        if (rf_streq(path, rf_nodes[i].path))
            return (int)i;
    }
    return -ES_ENOENT;
}

static int rf_alloc_slot(void)
{
    u32 i;

    for (i = 0; i < RF_NODE_MAX; i++) {
        if (!rf_nodes[i].path[0] && !rt_srv_ocb_in_use(i)) {
            if (i >= rf_nnode)
                rf_nnode = i + 1u;
            return (int)i;
        }
    }
    return -ES_ENOMEM;
}

static void rf_seed_dir(const char *path)
{
    int idx;

    if (rf_find(path) >= 0)
        return;
    idx = rf_alloc_slot();
    if (idx < 0)
        return;
    rf_strcpy(rf_nodes[idx].path, path);
    rf_nodes[idx].off = 0;
    rf_nodes[idx].size = 0;
    rf_nodes[idx].cow = 0;
    rf_nodes[idx].is_dir = 1;
}

static void rf_parse(void)
{
    const char *base = rt_ramfs_start;
    u32 total = (u32)(rt_ramfs_end - rt_ramfs_start);
    u32 pos = 0;

    while (pos + 110 <= total && rf_nnode < RF_NODE_MAX) {
        const char *p = base + pos;
        u32 filesize, namesize, dataoff;
        const char *name;
        struct rf_node *n;
        u32 k;

        if (p[0] != '0' || p[1] != '7' || p[2] != '0' ||
            p[3] != '7' || p[4] != '0' || p[5] != '1')
            break;
        filesize = rf_hex8(p + 54);
        namesize = rf_hex8(p + 94);
        if (namesize == 0 || namesize > 60)
            break;
        name = p + 110;
        if (pos + 110 + namesize > total)
            break;
        if (name[0] == 'T' && name[1] == 'R' && name[2] == 'A' &&
            name[3] == 'I' && name[4] == 'L' && name[5] == 'E' &&
            name[6] == 'R' && filesize == 0)
            break;
        dataoff = rf_align4(pos + 110 + namesize);
        if (dataoff + filesize > total)
            break;
        if (1u + (namesize - 1u) + 1u > sizeof(rf_nodes[0].path)) {
            pos = rf_align4(dataoff + filesize);
            continue;
        }
        n = &rf_nodes[rf_nnode++];
        n->path[0] = '/';
        for (k = 0; k + 1 < namesize; k++)
            n->path[1 + k] = name[k];
        n->path[namesize] = '\0';
        n->off = dataoff;
        n->size = filesize;
        n->cow = 0;
        n->is_dir = 0;
        pos = rf_align4(dataoff + filesize);
    }
    rf_seed_dir("/tmp");
}

#define RF_DIR_MAX  8u
struct rf_dir {
    u32 used;
    char prefix[RT_FD_DATA];
};
/* The server owns directory handles. Each process slot also has one
 * binding, reset before publication. Empty means detached, never root. */
static struct rf_dir rf_dirs[RF_DIR_MAX + RT_PROC_MAX];
static unsigned long dir_lock;
static u64 dir_epoch;

static char *rf_cwd(struct rt_proc *p)
{
    return rf_dirs[RF_DIR_MAX + p->pid - 1].prefix;
}

void rt_cwd_init(struct rt_proc *p, struct rt_proc *parent)
{
    u64 d = rt_spin_lock(&dir_lock);

    rf_strcpy(rf_cwd(p), parent ? rf_cwd(parent) : "/");
    rt_spin_unlock(&dir_lock, d);
}

u64 rt_dir_epoch(void)
{
    return __atomic_load_n(&dir_epoch, __ATOMIC_ACQUIRE);
}

int rt_cwd_set(struct rt_proc *p, const char *path, u64 epoch)
{
    u64 d = rt_spin_lock(&dir_lock);
    int rc = epoch == rt_dir_epoch() ? 0 : -ES_EAGAIN;

    if (!rc)
        rf_strcpy(rf_cwd(p), path);
    rt_spin_unlock(&dir_lock, d);
    return rc;
}

int rt_dir_path(struct rt_proc *p, struct rt_open_file *file, char *out)
{
    u64 d = rt_spin_lock(&dir_lock);
    const char *path = rf_cwd(p);

    if (file) {
        u32 id = file->ocb - RT_RAMFS_DIR_TAG;

        path = id && id <= RF_DIR_MAX ? rf_dirs[id - 1].prefix : file->path;
    }
    rf_strcpy(out, path);
    rt_spin_unlock(&dir_lock, d);
    return out[0] ? 0 : -ES_ENOENT;
}

static int rf_under(const char *b, const char *pre, u32 dl)
{
    u32 j;

    if (dl == 1u)
        return b[0] == '/';
    for (j = 0; j < dl; j++)
        if (b[j] != pre[j])
            return 0;
    return b[dl] == '/' || b[dl] == '\0';
}

/* Called only by the serial RAMFS server. No IPC under dir_lock. */
static void rf_move_dirs(const char *src, const char *dst)
{
    u32 sl = rf_strlen(src), dl = dst ? rf_strlen(dst) : 0;
    u64 d = rt_spin_lock(&dir_lock);

    for (u32 i = 0; i < RF_DIR_MAX + RT_PROC_MAX; i++) {
        char *path = rf_dirs[i].prefix;
        char tmp[RT_FD_DATA];

        if (!path[0])
            continue;
        if (dst && rf_streq(path, dst)) {
            path[0] = '\0';
        } else if (rf_under(path, src, sl)) {
            if (!dst || dl + rf_strlen(path) - sl >= RT_FD_DATA) {
                path[0] = '\0';
                continue;
            }
            rf_strcpy(tmp, dst);
            rf_strcpy(tmp + dl, path + sl);
            rf_strcpy(path, tmp);
        }
    }
    __atomic_store_n(&dir_epoch, rt_dir_epoch() + 1, __ATOMIC_RELEASE);
    rt_spin_unlock(&dir_lock, d);
}

static int rf_has_children(const char *pre)
{
    char norm[RT_FD_DATA];
    u32 i, dl = rf_trim(norm, pre);

    if (!dl || dl >= RT_FD_DATA)
        return 0;
    for (i = 0; i < RF_TOTAL_MAX; i++) {
        const char *b = rf_nodes[i].path;

        if (!b[0])
            continue;
        if (dl == 1u && norm[0] == '/')
            return 1;
        if (rf_under(b, norm, dl) && b[dl] == '/')
            return 1;
    }
    return 0;
}

static int rf_is_dir(const char *path)
{
    char norm[RT_FD_DATA];
    u32 dl = rf_trim(norm, path);
    int idx;

    if (!dl || dl >= RT_FD_DATA)
        return 0;
    if (dl == 1u && norm[0] == '/')
        return 1;
    idx = rf_find(norm);
    if (idx >= 0)
        return rf_nodes[idx].is_dir ? 1 : 0;
    return rf_has_children(norm);
}

static int rf_parent_check(const char *path)
{
    char parent[RT_FD_DATA];
    int slash = -1, pidx;
    u32 i;

    for (i = 0; i < RT_FD_DATA && path[i]; i++)
        if (path[i] == '/')
            slash = (int)i;
    if (slash < 0)
        return -ES_EINVAL;
    if (slash == 0)
        return 0;
    for (i = 0; i < (u32)slash; i++)
        parent[i] = path[i];
    parent[slash] = '\0';
    pidx = rf_find(parent);
    if (pidx >= 0)
        return rf_nodes[pidx].is_dir ? 0 : -ES_ENOTDIR;
    return rf_has_children(parent) ? 0 : -ES_ENOENT;
}

static void rf_unlink_node(u32 idx)
{
    struct rf_node *nd = &rf_nodes[idx];

    nd->path[0] = '\0';
    if (rt_srv_ocb_in_use(idx))
        return;
    if (nd->cow)
        rt_as_page_free(nd->cow);
    *nd = (struct rf_node){0};
}

/* Service-owned nodes never enter the page allocator or the COW path. */
static void publish_cores(void)
{
    char path[] = "/var/core/core.0";

    _Static_assert(RT_PROC_MAX <= 9, "single digit process slots");
    for (u32 i = 0; i < RT_PROC_MAX; i++) {
        u32 n = rt_core_take(i + 1, core_files[i]);
        u32 idx = RF_NODE_MAX + i;

        if (!n)
            continue;
        path[sizeof(path) - 2] = (char)('1' + i);
        if (!rf_nodes[idx].path[0]) {
            core_count++;
            rf_strcpy(rf_nodes[idx].path, path);
        }
        rf_nodes[idx].cow = (u32)(u64)core_files[i];
        rf_nodes[idx].size = n;
        rf_nodes[idx].is_dir = 0;
    }
}

static long rf_handle_rename(int chid, struct rt_recvinfo ri,
                             const struct rt_fdreq *req)
{
    char src[RT_FD_DATA], dst_raw[RT_FD_DATA], dst[RT_FD_DATA];
    u32 slen, dlen, i;
    int sidx, didx, prc;
    bool src_dir, dst_dir;

    if (ri.len != sizeof(struct rt_fdrename))
        return -ES_EINVAL;
    if (rt_msg_read(chid, ri.rcvid, sizeof(*req), dst_raw, sizeof(dst_raw)) !=
        (long)sizeof(dst_raw))
        return -ES_EINVAL;
    dst_raw[RT_FD_DATA - 1] = '\0';
    if (req->a & ~1u)
        return -ES_EINVAL;
    slen = rf_trim(src, req->data);
    dlen = rf_trim(dst, dst_raw);
    if (!slen || !dlen || src[0] != '/' || dst[0] != '/')
        return -ES_EINVAL;
    if (rt_ramfs_is_core_path(src) || rt_ramfs_is_core_path(dst))
        return -ES_EPERM;
    if ((slen == 1u && src[0] == '/') || (dlen == 1u && dst[0] == '/'))
        return -ES_EBUSY;

    sidx = rf_find(src);
    if (sidx >= 0)
        src_dir = rf_nodes[sidx].is_dir != 0;
    else if (rf_has_children(src))
        src_dir = true;
    else
        return -ES_ENOENT;

    if (rf_streq(src, dst))
        return 0;
    if (src_dir && rf_under(dst, src, slen) && dst[slen] == '/')
        return -ES_EINVAL;

    prc = rf_parent_check(dst);
    if (prc < 0)
        return prc;

    didx = rf_find(dst);
    if (didx >= 0)
        dst_dir = rf_nodes[didx].is_dir != 0;
    else
        dst_dir = rf_has_children(dst) != 0;

    if (didx >= 0 || dst_dir) {
        if (req->a & 1u)
            return -ES_EEXIST;
        if (src_dir && !dst_dir)
            return -ES_ENOTDIR;
        if (!src_dir && dst_dir)
            return -ES_EISDIR;
        if (src_dir && dst_dir && rf_has_children(dst))
            return -ES_ENOTEMPTY;
    }

    if (src_dir) {
        for (i = 0; i < RF_TOTAL_MAX; i++) {
            const char *b = rf_nodes[i].path;

            if (!b[0] || !rf_under(b, src, slen) || b[slen] != '/')
                continue;
            if (i >= RF_NODE_MAX)
                return -ES_EPERM;
            if (dlen + (rf_strlen(b) - slen) >= RT_FD_DATA)
                return -ES_ENAMETOOLONG;
        }
    }

    if (didx >= 0)
        rf_unlink_node((u32)didx);
    if (src_dir)
        rf_move_dirs(src, dst);

    if (sidx >= 0)
        rf_strcpy(rf_nodes[sidx].path, dst);

    if (src_dir) {
        for (i = 0; i < RF_NODE_MAX; i++) {
            char tmp[RT_FD_DATA];
            const char *b = rf_nodes[i].path;
            u32 j, k = 0;

            if (!b[0] || !rf_under(b, src, slen) || b[slen] != '/')
                continue;
            for (j = 0; j < dlen; j++)
                tmp[k++] = dst[j];
            for (j = slen; b[j] && k + 1 < RT_FD_DATA; j++)
                tmp[k++] = b[j];
            tmp[k] = '\0';
            rf_strcpy(rf_nodes[i].path, tmp);
        }
    }
    return 0;
}

void rt_srv_ramfs(void *arg)
{
    struct rt_fdreq req;
    struct rt_recvinfo ri;
    int chid;
    long r;
    u32 i;

    (void)arg;
    chid = rt_msg_ch_create(0);
    if (chid <= 0)
        return;
    rf_parse();
    rt_msg_name_attach("/dev/ramfs", chid);
    for (;;) {
        if (rt_msg_recv(chid, &req, sizeof(req), RT_WAIT_FOREVER, &ri) != 0)
            continue;
        if (ri.rcvid == 0)
            continue;
        r = -ES_EINVAL;
        switch (req.op) {
        case RT_FDOP_OPEN: {
            char norm[RT_FD_DATA];
            int idx;

            if (rt_ramfs_is_core_path(req.data)) {
                if (ri.from_user) {
                    r = -ES_EPERM;
                    break;
                }
                publish_cores();
            }
            rf_trim(norm, req.data);
            idx = rf_find(norm);
            if (idx >= 0 && !rf_nodes[idx].is_dir) {
                r = (long)rt_srv_ocb_alloc((u32)idx);
                break;
            }
            if (rf_streq(norm, "/dev/ramfs")) {
                r = 0;
                break;
            }
            if (rf_is_dir(norm)) {
                u32 k2;

                for (k2 = 0; k2 < RF_DIR_MAX; k2++) {
                    if (!rf_dirs[k2].used) {
                        rf_dirs[k2].used = 1;
                        rf_strcpy(rf_dirs[k2].prefix, norm);
                        r = (long)(RT_RAMFS_DIR_TAG | (k2 + 1u));
                        break;
                    }
                }
                if (k2 == RF_DIR_MAX)
                    r = -ES_ENOMEM;
                break;
            }
            r = -ES_ENOENT;
            break;
        }
        case RT_FDOP_READ: {
            struct srv_ocb *o = req.ocb >= RT_RAMFS_DIR_TAG ? NULL :
                rt_srv_ocb_get((int)req.ocb);
            struct rf_node *nd;
            const char *src;
            u32 n;

            if (!o || o->node >= RF_TOTAL_MAX) {
                rt_msg_reply(chid, ri.rcvid, NULL, 0,
                             req.ocb >= RT_RAMFS_DIR_TAG ? -ES_EISDIR : -ES_EBADF);
                continue;
            }
            nd = &rf_nodes[o->node];
            if (nd->is_dir) {
                r = -ES_EISDIR;
                break;
            }
            if (ri.from_user && rt_ramfs_is_core_path(nd->path)) {
                r = -ES_EPERM;
                break;
            }
            n = req.a > RT_FD_RDATA ? RT_FD_RDATA : req.a;
            if (o->off >= nd->size)
                n = 0;
            else if (n > nd->size - o->off)
                n = nd->size - o->off;
            src = nd->cow ? (const char *)(unsigned long)nd->cow + o->off
                          : rt_ramfs_start + nd->off + o->off;
            o->off += n;
            rt_msg_reply(chid, ri.rcvid, src, n, (long)n);
            continue;
        }
        case RT_FDOP_WRITE: {
            struct srv_ocb *o = req.ocb >= RT_RAMFS_DIR_TAG ? NULL :
                rt_srv_ocb_get((int)req.ocb);
            struct rf_node *nd;
            u32 n = req.a > RT_FD_DATA ? RT_FD_DATA : req.a;
            u32 i2;

            if (!o || o->node >= RF_TOTAL_MAX) {
                r = req.ocb >= RT_RAMFS_DIR_TAG ? -ES_EISDIR : -ES_EBADF;
                break;
            }
            nd = &rf_nodes[o->node];
            if (nd->is_dir) {
                r = -ES_EISDIR;
                break;
            }
            if (rt_ramfs_is_core_path(nd->path)) {
                r = -ES_EPERM;
                break;
            }
            if (req.rsv & RT_FDWRITE_APPEND)
                o->off = nd->size;
            if (o->off > 4096u || n > 4096u - o->off) {
                r = -ES_ENOMEM;
                break;
            }
            if (!nd->cow) {
                u64 pg = rt_as_page_alloc();

                if (!pg) {
                    r = -ES_ENOMEM;
                    break;
                }
                nd->cow = (u32)pg;
                for (i2 = 0; i2 < nd->size && i2 < 4096u; i2++)
                    ((char *)(unsigned long)pg)[i2] =
                        rt_ramfs_start[nd->off + i2];
                for (; i2 < 4096u; i2++)
                    ((char *)(unsigned long)pg)[i2] = 0;
            }
            for (i2 = 0; i2 < n; i2++)
                ((char *)(unsigned long)nd->cow)[o->off + i2] =
                    req.data[i2];
            o->off += n;
            if (o->off > nd->size)
                nd->size = o->off;
            r = (long)n;
            break;
        }
        case RT_FDOP_CLOSE:
            if (!req.ocb) {
                r = 0;
            } else if (req.ocb >= RT_RAMFS_DIR_TAG) {
                u32 d = req.ocb & 0xFFu;

                if (d && d <= RF_DIR_MAX && rf_dirs[d - 1].used)
                    rf_dirs[d - 1].used = 0;
                r = 0;
            } else {
                struct srv_ocb *o = rt_srv_ocb_get((int)req.ocb);
                u32 node = o ? o->node : RF_TOTAL_MAX;

                r = rt_srv_ocb_release((int)req.ocb);
                if (!r && node < RF_NODE_MAX && !rf_nodes[node].path[0])
                    rf_unlink_node(node);
            }
            break;
        case RT_FDOP_POLL: {
            struct srv_ocb *o = req.ocb >= RT_RAMFS_DIR_TAG ? NULL :
                rt_srv_ocb_get((int)req.ocb);

            /* A regular file read also completes immediately at EOF. */
            if (req.ocb >= RT_RAMFS_DIR_TAG)
                r = RT_POLLIN;
            else if (!o || o->node >= RF_TOTAL_MAX)
                r = -ES_EBADF;
            else
                r = RT_POLLIN | RT_POLLOUT;
            break;
        }
        case RT_FDOP_DUP:
            if (!req.ocb || req.ocb >= RT_RAMFS_DIR_TAG) {
                r = 0;
                break;
            }
            r = rt_srv_ocb_ref((int)req.ocb);
            break;
        case RT_FDOP_SEEK: {
            struct srv_ocb *o = req.ocb >= RT_RAMFS_DIR_TAG ? NULL :
                rt_srv_ocb_get((int)req.ocb);

            if (!o || o->node >= RF_TOTAL_MAX) {
                r = req.ocb >= RT_RAMFS_DIR_TAG ? -ES_EISDIR : -ES_EBADF;
                break;
            }
            if (req.rsv == 1u)
                o->off += req.a;
            else if (req.rsv == 2u)
                o->off = rf_nodes[o->node].size + req.a;
            else
                o->off = req.a;
            if (o->off > rf_nodes[o->node].size)
                o->off = rf_nodes[o->node].size;
            r = (long)o->off;
            break;
        }
        case RT_FDOP_CREATE: {
            char norm[RT_FD_DATA];
            u32 dl = rf_trim(norm, req.data);
            int idx;

            if (!dl || norm[0] != '/') {
                r = -ES_EINVAL;
                break;
            }
            if (dl == 1u && norm[0] == '/') {
                r = -ES_EISDIR;
                break;
            }
            if (rt_ramfs_is_core_path(norm)) {
                r = -ES_EPERM;
                break;
            }
            idx = rf_find(norm);
            if (idx >= 0) {
                r = rf_nodes[idx].is_dir ? -ES_EISDIR : -ES_EEXIST;
                break;
            }
            if (rf_is_dir(norm)) {
                r = -ES_EISDIR;
                break;
            }
            if (req.rsv & RT_FDCREATE_STRICT_PARENT) {
                int prc = rf_parent_check(norm);

                if (prc < 0) {
                    r = prc;
                    break;
                }
            }
            idx = rf_alloc_slot();
            if (idx < 0) {
                r = idx;
                break;
            }
            rf_strcpy(rf_nodes[idx].path, norm);
            rf_nodes[idx].off = 0;
            rf_nodes[idx].size = 0;
            rf_nodes[idx].cow = 0;
            rf_nodes[idx].is_dir = 0;
            r = (long)rt_srv_ocb_alloc((u32)idx);
            if (r < 0) {
                rf_nodes[idx].path[0] = '\0';
            }
            break;
        }
        case RT_FDOP_MKDIR: {
            char norm[RT_FD_DATA];
            u32 dl = rf_trim(norm, req.data);
            int idx, prc;

            if (!dl || norm[0] != '/') {
                r = -ES_EINVAL;
                break;
            }
            if (rt_ramfs_is_core_path(norm)) {
                r = -ES_EPERM;
                break;
            }
            if ((dl == 1u && norm[0] == '/') || rf_find(norm) >= 0 ||
                rf_is_dir(norm)) {
                r = -ES_EEXIST;
                break;
            }
            prc = rf_parent_check(norm);
            if (prc < 0) {
                r = prc;
                break;
            }
            idx = rf_alloc_slot();
            if (idx < 0) {
                r = idx;
                break;
            }
            rf_strcpy(rf_nodes[idx].path, norm);
            rf_nodes[idx].off = 0;
            rf_nodes[idx].size = 0;
            rf_nodes[idx].cow = 0;
            rf_nodes[idx].is_dir = 1;
            r = 0;
            break;
        }
        case RT_FDOP_UNLINK: {
            char norm[RT_FD_DATA];
            u32 dl = rf_trim(norm, req.data);
            int idx;

            if (!dl || norm[0] != '/') {
                r = -ES_EINVAL;
                break;
            }
            if (rt_ramfs_is_core_path(norm)) {
                r = -ES_EPERM;
                break;
            }
            if (dl == 1u && norm[0] == '/') {
                r = -ES_EBUSY;
                break;
            }
            idx = rf_find(norm);
            if (req.rsv & RT_FDUNLINK_DIR) {
                if (idx >= 0 && !rf_nodes[idx].is_dir) {
                    r = -ES_ENOTDIR;
                    break;
                }
                if (!rf_is_dir(norm)) {
                    r = -ES_ENOENT;
                    break;
                }
                if (rf_has_children(norm)) {
                    r = -ES_ENOTEMPTY;
                    break;
                }
                rf_move_dirs(norm, NULL);
                if (idx >= 0) {
                    rf_nodes[idx].path[0] = '\0';
                    rf_nodes[idx].is_dir = 0;
                    rf_nodes[idx].size = 0;
                }
                r = 0;
                break;
            }
            if (idx < 0) {
                r = rf_is_dir(norm) ? -ES_EISDIR : -ES_ENOENT;
                break;
            }
            if (rf_nodes[idx].is_dir) {
                r = -ES_EISDIR;
                break;
            }
            rf_unlink_node((u32)idx);
            r = 0;
            break;
        }
        case RT_FDOP_TRUNCATE: {
            struct srv_ocb *o = req.ocb >= RT_RAMFS_DIR_TAG ? NULL :
                rt_srv_ocb_get((int)req.ocb);
            struct rf_node *nd;
            u32 i2;

            if (req.ocb >= RT_RAMFS_DIR_TAG) {
                r = -ES_EISDIR;
                break;
            }
            if (!o || o->node >= RF_TOTAL_MAX) {
                r = -ES_EBADF;
                break;
            }
            nd = &rf_nodes[o->node];
            if (nd->is_dir) {
                r = -ES_EISDIR;
                break;
            }
            if (rt_ramfs_is_core_path(nd->path)) {
                r = -ES_EPERM;
                break;
            }
            if (req.a > 4096u) {
                r = -ES_EINVAL;
                break;
            }
            if (req.a == 0u) {
                if (nd->cow) {
                    char *buf = (char *)(unsigned long)nd->cow;

                    for (i2 = 0; i2 < nd->size && i2 < 4096u; i2++)
                        buf[i2] = 0;
                }
                nd->size = 0;
                r = 0;
                break;
            }
            if (!nd->cow) {
                u64 pg = rt_as_page_alloc();

                if (!pg) {
                    r = -ES_ENOMEM;
                    break;
                }
                nd->cow = (u32)pg;
                for (i2 = 0; i2 < nd->size && i2 < 4096u; i2++)
                    ((char *)(unsigned long)pg)[i2] =
                        rt_ramfs_start[nd->off + i2];
                for (; i2 < 4096u; i2++)
                    ((char *)(unsigned long)pg)[i2] = 0;
            } else if (req.a < nd->size) {
                char *buf = (char *)(unsigned long)nd->cow;

                for (i2 = req.a; i2 < nd->size && i2 < 4096u; i2++)
                    buf[i2] = 0;
            } else if (req.a > nd->size) {
                char *buf = (char *)(unsigned long)nd->cow;

                for (i2 = nd->size; i2 < req.a && i2 < 4096u; i2++)
                    buf[i2] = 0;
            }
            nd->size = req.a;
            r = 0;
            break;
        }
        case RT_FDOP_RENAME:
            r = rf_handle_rename(chid, ri, &req);
            break;
        /*
         * Reply once per request. A second reply would overwrite the lookup
         * result.
         */
        case RT_FDOP_READDIR: {
            /* Type byte followed by the full NUL-terminated path. */
            char out[1u + sizeof(rf_nodes[0].path)];
            _Static_assert(sizeof(out) <= RT_FD_RDATA, "directory reply");
            u32 cur = req.a, next = 0, k = 0;
            int answered = 0;

            if (req.ocb >= RT_RAMFS_DIR_TAG) {
                u32 d = req.ocb & 0xFFu;
                struct rf_dir *dir = d && d <= RF_DIR_MAX &&
                    rf_dirs[d - 1].used ? &rf_dirs[d - 1] : NULL;
                u32 dl = 0;

                if (!dir) {
                    rt_msg_reply(chid, ri.rcvid, NULL, 0, -ES_EBADF);
                    continue;
                }
                if (!dir->prefix[0]) {
                    r = -ES_ENOENT;
                    break;
                }
                dl = rf_strlen(dir->prefix);
                for (i = cur; i < RF_TOTAL_MAX && !answered; i++) {
                    const char *b = rf_nodes[i].path;
                    const char *c;
                    u32 cl = 0, first = 1, i2;

                    if (!b[0] || !rf_under(b, dir->prefix, dl) ||
                        (dl > 1u && b[dl] != '/'))
                        continue;
                    if (dl == 1u && b[1] == '\0')
                        continue;
                    c = b + (dl == 1u ? 1u : dl + 1u);
                    while (c[cl] && c[cl] != '/')
                        cl++;
                    for (i2 = 0; i2 < i; i2++) {
                        const char *o = rf_nodes[i2].path;
                        const char *c2;
                        u32 ol = 0, m;

                        if (!o[0] || !rf_under(o, dir->prefix, dl) ||
                            (dl > 1u && o[dl] != '/'))
                            continue;
                        if (dl == 1u && o[1] == '\0')
                            continue;
                        c2 = o + (dl == 1u ? 1u : dl + 1u);
                        while (c2[ol] && c2[ol] != '/')
                            ol++;
                        if (ol != cl)
                            continue;
                        for (m = 0; m < cl && c2[m] == c[m]; m++)
                            ;
                        if (m == cl) {
                            first = 0;
                            break;
                        }
                    }
                    if (!first)
                        continue;
                    {
                        u8 dt = 8u;
                        u32 plen = (dl == 1u ? 1u : dl + 1u) + cl;
                        u32 i3;

                        for (i3 = 0; i3 < RF_TOTAL_MAX; i3++) {
                            const char *o = rf_nodes[i3].path;

                            if (!o[0])
                                continue;
                            if (rf_under(o, b, plen) &&
                                (o[plen] == '/' ||
                                 (o[plen] == '\0' && rf_nodes[i3].is_dir))) {
                                dt = 4u;
                                break;
                            }
                        }
                        out[0] = (char)dt;
                        for (k = 1; k - 1 < cl && k + 1 < sizeof(out); k++)
                            out[k] = c[k - 1];
                        out[k] = '\0';
                        k++;
                        next = i + 1u;
                        answered = 1;
                    }
                }
            } else {
                for (i = cur; i < RF_TOTAL_MAX && !answered; i++) {
                    if (!rf_nodes[i].path[0] || rf_nodes[i].is_dir)
                        continue;
                    out[0] = (char)8u;
                    for (k = 1; k + 1 < sizeof(out) &&
                                rf_nodes[i].path[k - 1]; k++)
                        out[k] = rf_nodes[i].path[k - 1];
                    out[k] = '\0';
                    k++;
                    next = i + 1u;
                    answered = 1;
                }
            }
            if (answered)
                rt_msg_reply(chid, ri.rcvid, out, k, (long)next);
            else
                rt_msg_reply(chid, ri.rcvid, NULL, 0, 0);
            continue;
        }
        case RT_FDOP_STAT: {
            char norm[RT_FD_DATA];
            int idx;

            rf_trim(norm, req.data);
            idx = rf_find(norm);
            if (idx >= 0 && !rf_nodes[idx].is_dir) {
                r = ((long)0x81A4u << 32) | rf_nodes[idx].size;
                break;
            }
            if (rf_is_dir(norm))
                r = (long)0x41EDu << 32;
            else
                r = -ES_ENOENT;
            break;
        }
        case RT_FDOP_FSTAT: {
            if (req.ocb >= RT_RAMFS_DIR_TAG) {
                r = (long)0x41EDu << 32;
                break;
            }
            struct srv_ocb *o = rt_srv_ocb_get((int)req.ocb);

            if (!o || o->node >= RF_TOTAL_MAX) {
                r = -ES_EBADF;
                break;
            }
            if (rf_nodes[o->node].is_dir)
                r = (long)0x41EDu << 32;
            else
                r = ((long)0x81A4u << 32) | rf_nodes[o->node].size;
            break;
        }
        case RT_FDOP_MMAP_PAGE: {
            struct srv_ocb *o = req.ocb >= RT_RAMFS_DIR_TAG ? NULL :
                rt_srv_ocb_get((int)req.ocb);
            struct rf_node *nd;
            u64 dst_pa = 0;
            u32 off = req.a, n = 0, i2;
            const char *src;
            char *dst;

            if (ri.from_user) {
                r = -ES_EPERM;
                break;
            }
            if (!o || o->node >= RF_TOTAL_MAX) {
                r = req.ocb >= RT_RAMFS_DIR_TAG ? -ES_EINVAL : -ES_EBADF;
                break;
            }
            nd = &rf_nodes[o->node];
            if (nd->is_dir) {
                r = -ES_EISDIR;
                break;
            }
            if (rt_ramfs_is_core_path(nd->path)) {
                r = -ES_EPERM;
                break;
            }
            for (i2 = 0; i2 < 8; i2++)
                dst_pa |= ((u64)(u8)req.data[i2]) << (i2 * 8);
            if (!rt_as_pool_owned_pa(dst_pa) || (off & 4095u)) {
                r = -ES_EINVAL;
                break;
            }
            if (req.rsv == 1u && off >= nd->size) {
                r = -ES_EINVAL;
                break;
            }
            dst = (char *)(unsigned long)dst_pa;
            if (off < nd->size) {
                n = nd->size - off;
                if (n > 4096u)
                    n = 4096u;
                src = (nd->cow ? (const char *)(unsigned long)nd->cow
                               : rt_ramfs_start + nd->off) + off;
                for (i2 = 0; i2 < n; i2++)
                    dst[i2] = src[i2];
            }
            for (i2 = n; i2 < 4096u; i2++)
                dst[i2] = 0;
            r = (long)nd->size;
            break;
        }
        default:
            r = -ES_EINVAL;
        }
        rt_msg_reply(chid, ri.rcvid, NULL, 0, r);
    }
}
