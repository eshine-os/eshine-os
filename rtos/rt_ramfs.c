/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "include/rt_cpio.h"
#include "include/rt_fsrv_int.h"

extern const char rt_ramfs_start[];
extern const char rt_ramfs_end[];

#define RF_NODE_MAX 24u

struct rf_node {
    char path[48];
    u32 off;
    u32 size;
    u32 cow;
};

static struct rf_node rf_nodes[RF_NODE_MAX + RT_PROC_MAX];
static u8 core_files[RT_PROC_MAX][RT_CORE_BYTES];
static u32 core_count;
static u32 rf_nnode;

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
    return rf_nnode;
}

static u32 rf_align4(u32 x)
{
    return (x + 3u) & ~3u;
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
        pos = rf_align4(dataoff + filesize);
    }
}

static int rf_find(const char *path)
{
    u32 i, j;

    for (i = 0; i < rf_nnode; i++) {
        const char *b = rf_nodes[i].path;

        if (!b[0])
            continue;
        for (j = 0; j < RT_FD_DATA; j++) {
            if (path[j] != b[j])
                break;
            if (path[j] == '\0')
                return (int)i;
        }
    }
    return -2;
}

#define RF_DIR_TAG  0x100u
#define RF_DIR_MAX  4u
struct rf_dir {
    u32 used;
    char prefix[RT_FD_DATA];
};
static struct rf_dir rf_dirs[RF_DIR_MAX];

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

/* opendir may include a trailing slash. Match only actual descendants
 * so that a regular file followed by '/' cannot become a directory. */
static int rf_directory(char *pre)
{
    u32 i, dl = 0;

    while (dl < RT_FD_DATA && pre[dl])
        dl++;
    if (!dl || dl == RT_FD_DATA)
        return 0;
    while (dl > 1 && pre[dl - 1] == '/')
        pre[--dl] = '\0';

    for (i = 0; i < rf_nnode; i++)
        if (rf_under(rf_nodes[i].path, pre, dl) &&
            (dl == 1 || rf_nodes[i].path[dl] == '/'))
            return 1;
    return 0;
}

/* Service-owned nodes never enter the page allocator or the COW path. */
static void publish_cores(void)
{
    char path[] = "/var/core/core.0";

    _Static_assert(RT_PROC_MAX <= 9, "single digit process slots");
    for (u32 i = 0; i < RT_PROC_MAX; i++) {
        u32 n = rt_core_take(i + 1, core_files[i]);
        int idx;

        if (!n)
            continue;
        path[sizeof(path) - 2] = '1' + i;
        idx = rf_find(path);
        if (idx < 0) {
            idx = rf_nnode++;
            core_count++;
            for (u32 j = 0; j < sizeof(path); j++)
                rf_nodes[idx].path[j] = path[j];
        }
        rf_nodes[idx].cow = (u32)(u64)core_files[i];
        rf_nodes[idx].size = n;
    }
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
    for (i = 0; i < rf_nnode; i++)
        rt_msg_name_attach(rf_nodes[i].path, chid);
    rt_msg_name_attach("/dev/ramfs", chid);
    for (;;) {
        if (rt_msg_recv(chid, &req, sizeof(req), RT_WAIT_FOREVER, &ri) != 0)
            continue;
        if (ri.rcvid == 0)
            continue;
        r = -22;
        switch (req.op) {
        case RT_FDOP_OPEN: {
            if (rt_ramfs_is_core_path(req.data)) {
                if (ri.from_user) {
                    r = -1;
                    break;
                }
                publish_cores();
            }
            int idx = rf_find(req.data);

            if (idx >= 0) {
                r = (long)rt_srv_ocb_alloc((u32)idx);
                break;
            }
            if (req.data[0] == '/' && req.data[1] == 'd' &&
                req.data[2] == 'e' && req.data[3] == 'v' &&
                req.data[4] == '/' && req.data[5] == 'r' &&
                req.data[6] == 'a' && req.data[7] == 'm' &&
                req.data[8] == 'f' && req.data[9] == 's' &&
                !req.data[10]) {
                r = 0;
                break;
            }
            {
                u32 k2;

                if (rf_directory(req.data)) {
                    for (k2 = 0; k2 < RF_DIR_MAX; k2++)
                        if (!rf_dirs[k2].used) {
                            u32 m;

                            rf_dirs[k2].used = 1;
                            for (m = 0; m + 1 < RT_FD_DATA && req.data[m]; m++)
                                rf_dirs[k2].prefix[m] = req.data[m];
                            rf_dirs[k2].prefix[m] = '\0';
                            r = (long)(RF_DIR_TAG | (k2 + 1));
                            break;
                        }
                    if (k2 == RF_DIR_MAX)
                        r = -12;
                    break;
                }
            }
            r = -2;
            break;
        }
        case RT_FDOP_READ: {
            struct srv_ocb *o = req.ocb >= RF_DIR_TAG ? NULL :
                rt_srv_ocb_get((int)req.ocb);
            struct rf_node *nd;
            const char *src;
            u32 n;

            if (!o || o->node >= rf_nnode) {
                rt_msg_reply(chid, ri.rcvid, NULL, 0,
                             req.ocb >= RF_DIR_TAG ? -21 : -9);
                continue;
            }
            nd = &rf_nodes[o->node];
            if (ri.from_user && rt_ramfs_is_core_path(nd->path)) {
                r = -1;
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
            struct srv_ocb *o = rt_srv_ocb_get((int)req.ocb);
            struct rf_node *nd;
            u32 n = req.a > RT_FD_DATA ? RT_FD_DATA : req.a;
            u32 i2;

            if (!o || o->node >= rf_nnode) {
                r = -9;
                break;
            }
            nd = &rf_nodes[o->node];
            if (rt_ramfs_is_core_path(nd->path)) {
                r = -1;
                break;
            }
            if (o->off + n > 4096u) {
                r = -12;
                break;
            }
            if (!nd->cow) {
                u64 pg = rt_as_page_alloc();

                if (!pg) {
                    r = -12;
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
            if (!req.ocb)
                r = 0;
            else if (req.ocb >= RF_DIR_TAG) {
                u32 d = req.ocb & 0xFFu;

                if (d && d <= RF_DIR_MAX && rf_dirs[d - 1].used)
                    rf_dirs[d - 1].used = 0;
                r = 0;
            } else
                r = rt_srv_ocb_release((int)req.ocb);
            break;
        case RT_FDOP_POLL: {
            struct srv_ocb *o = rt_srv_ocb_get((int)req.ocb);
            struct rf_node *nd;

            if (!o || o->node >= rf_nnode) {
                r = req.ocb >= RF_DIR_TAG ? 1 : -9;
                break;
            }
            nd = &rf_nodes[o->node];
            r = o->off < nd->size ? 1 : 0;
            break;
        }
        case RT_FDOP_DUP:
            if (!req.ocb || req.ocb >= RF_DIR_TAG) {
                r = 0;
                break;
            }
            r = rt_srv_ocb_ref((int)req.ocb);
            break;
        case RT_FDOP_SEEK: {
            struct srv_ocb *o = rt_srv_ocb_get((int)req.ocb);

            if (!o) {
                r = -9;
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
            int idx = rf_find(req.data);

            if (idx >= 0) {
                r = -17;
                break;
            }
            if (rt_ramfs_is_core_path(req.data)) {
                r = -1;
                break;
            }
            if (rf_nnode - core_count >= RF_NODE_MAX) {
                r = -12;
                break;
            }
            idx = (int)rf_nnode++;
            {
                struct rf_node *nd = &rf_nodes[idx];
                u32 k;

                for (k = 0; k + 1 < RT_FD_DATA && req.data[k]; k++)
                    nd->path[k] = req.data[k];
                nd->path[k] = '\0';
                nd->off = 0;
                nd->size = 0;
                nd->cow = 0;
            }
            rt_msg_name_attach(rf_nodes[idx].path, chid);
            r = (long)rt_srv_ocb_alloc((u32)idx);
            break;
        }
        case RT_FDOP_UNLINK: {
            int idx = rf_find(req.data);

            if (idx < 0) {
                r = -2;
                break;
            }
            if (rt_ramfs_is_core_path(req.data)) {
                r = -1;
                break;
            }
            if (rf_nodes[idx].cow)
                rt_as_page_free(rf_nodes[idx].cow);
            rf_nodes[idx].cow = 0;
            rf_nodes[idx].path[0] = '\0';
            rf_nodes[idx].size = 0;
            rt_msg_name_detach(req.data);
            r = 0;
            break;
        }
        /*
         * Reply once per request. A second reply would overwrite the lookup
         * result.
         */
        case RT_FDOP_READDIR: {
            u32 cur = req.a, live = 0, k = 0;
            int answered = 0;

            if (req.ocb >= RF_DIR_TAG) {
                u32 d = req.ocb & 0xFFu;
                struct rf_dir *dir = d && d <= RF_DIR_MAX &&
                    rf_dirs[d - 1].used ? &rf_dirs[d - 1] : NULL;
                u32 dl = 0;

                if (!dir) {
                    rt_msg_reply(chid, ri.rcvid, NULL, 0, -9);
                    continue;
                }
                while (dir->prefix[dl] && dl < RT_FD_DATA)
                    dl++;
                for (i = 0; i < rf_nnode && !answered; i++) {
                    const char *b = rf_nodes[i].path;
                    const char *c;
                    u32 cl = 0, first = 1, i2;

                    if (!b[0] || !rf_under(b, dir->prefix, dl) ||
                        (dl > 1u && b[dl] != '/'))
                        continue;
                    c = b + (dl == 1u ? 1u : dl + 1u);
                                 /*
                                  * The root prefix already includes the
                                  * separator.
                                  */
                    while (c[cl] && c[cl] != '/')
                        cl++;
                    for (i2 = 0; i2 < i; i2++) {
                        const char *o = rf_nodes[i2].path;
                        const char *c2;
                        u32 ol = 0, m;

                        if (!o[0] || !rf_under(o, dir->prefix, dl) ||
                            (dl > 1u && o[dl] != '/'))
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
                    if (live == cur) {
                        u8 dt = 8u;
                        u32 i3;

                        for (i3 = 0; i3 < rf_nnode; i3++) {
                            const char *o = rf_nodes[i3].path;

                            if (!o[0])
                                continue;
                            if (rf_under(o, b, dl + 1 + cl) &&
                                o[dl + 1 + cl] == '/') {
                                dt = 4u;
                                break;
                            }
                        }
                        req.data[0] = (char)dt;
                        for (k = 1; k - 1 < cl && k + 1 < RT_FD_RDATA; k++)
                            req.data[k] = c[k - 1];
                        req.data[k] = '\0';
                        k++;
                        answered = 1;
                    } else {
                        live++;
                    }
                }
            } else {
                for (i = 0; i < rf_nnode && !answered; i++) {
                    if (!rf_nodes[i].path[0])
                        continue;
                    if (live == cur) {
                        req.data[0] = (char)8u;
                        for (k = 1; k + 1 < RT_FD_RDATA &&
                                    rf_nodes[i].path[k - 1]; k++)
                            req.data[k] = rf_nodes[i].path[k - 1];
                        req.data[k] = '\0';
                        k++;
                        answered = 1;
                    } else {
                        live++;
                    }
                }
            }
            if (answered)
                rt_msg_reply(chid, ri.rcvid, req.data, k, (long)(live + 1));
            else
                rt_msg_reply(chid, ri.rcvid, NULL, 0, 0);
            continue;
        }
        case RT_FDOP_STAT: {
            int idx = rf_find(req.data);

            if (idx >= 0) {
                r = ((long)0x81A4u << 32) | rf_nodes[idx].size;
                break;
            }
            {
                if (rf_directory(req.data))
                    r = (long)0x41EDu << 32;
                else
                    r = -2;
            }
            break;
        }
        case RT_FDOP_MMAP_PAGE: {
            struct srv_ocb *o = req.ocb >= RF_DIR_TAG ? NULL :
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
            if (!o || o->node >= rf_nnode) {
                r = req.ocb >= RF_DIR_TAG ? -ES_EINVAL : -ES_EBADF;
                break;
            }
            nd = &rf_nodes[o->node];
            if (!nd->path[0]) {
                r = -ES_ENOENT;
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
            r = -22;
        }
        rt_msg_reply(chid, ri.rcvid, NULL, 0, r);
    }
}
