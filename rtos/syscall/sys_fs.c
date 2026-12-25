/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "include/rt_fsrv_int.h"
#include "sys_internal.h"

long sys_read(u64 *frame)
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
        r = sys_access_ok(ub, len) ? rt_fd_read_file(file, kbuf, (u32)len)
                               : -ES_EFAULT;
        rt_fd_put(file);
        if (r > 0 && rt_copy_to_user(ub, kbuf, (u64)r))
            return -ES_EFAULT;
        return r;
    }
    if (!sys_access_ok(ub, 1)) {
        if (file)
            rt_fd_put(file);
        return -ES_EFAULT;
    }
    if (file)
        rt_fd_put(file);
    for (;;) {
        c = rt_getc_nb();
        if (c == -ES_EACCES)
            return c;
        sys_console_input(frame, c);
        if (c >= 0)
            break;
        rt_block_rx();
    }
    if (c == 0x04)
        return 0;
    char byte = (char)c;

    return rt_copy_to_user(ub, &byte, 1) ? -ES_EFAULT : 1;
}

long sys_write(u64 *frame)
{
    const char *ub = (const char *)FR(1);
    u64 len = FR(2);
    char kbuf[256];
    struct rt_open_file *file;
    bool console;
    long status;

    if (len > sizeof(kbuf))
        len = sizeof(kbuf);
    if (len && (!sys_access_ok(ub, len) || rt_copy_from_user(kbuf, ub, len)))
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

int sys_copy_in_str(char *dst, u64 uptr, u32 max)
{
    u32 i;

    for (i = 0; i + 1 < max; i++) {
        if (sys_copy_from_user_checked(&dst[i], (const void *)(uptr + i), 1))
            return -ES_EFAULT;
        if (!dst[i])
            return 0;
    }
    dst[i] = '\0';
    return 0;
}

void sys_kpath_norm(char *p)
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

static int sys_copy_in_str_strict(char *dst, u64 uptr, u32 max)
{
    u32 i;

    for (i = 0; i < max; i++) {
        if (sys_copy_from_user_checked(&dst[i], (const void *)(uptr + i), 1))
            return -ES_EFAULT;
        if (!dst[i])
            return 0;
    }
    return -ES_ENAMETOOLONG;
}

static void fs_copy_cwd(struct rt_proc *p, char *dst, u32 cap)
{
    u64 d = rt_spin_lock(&p->fd_lock);
    u32 i;

    for (i = 0; i + 1 < cap && p->cwd[i]; i++)
        dst[i] = p->cwd[i];
    dst[i] = '\0';
    if (!dst[0] && cap >= 2) {
        dst[0] = '/';
        dst[1] = '\0';
    }
    rt_spin_unlock(&p->fd_lock, d);
}

static void fs_set_cwd(struct rt_proc *p, const char *path)
{
    u64 d = rt_spin_lock(&p->fd_lock);
    u32 i;

    for (i = 0; i + 1 < sizeof(p->cwd) && path[i]; i++)
        p->cwd[i] = path[i];
    p->cwd[i] = '\0';
    rt_spin_unlock(&p->fd_lock, d);
}

int sys_resolve_path(struct rt_proc *p, int dirfd, u64 upath, char *out,
                     u32 cap, bool allow_empty, bool *trailing_slash)
{
    char raw[96];
    char combined[160];
    const char *s;
    u32 raw_len = 0, pos = 0, len = 1;
    int rc;

    if (!p || !out || cap < 2u)
        return -ES_EINVAL;
    rc = sys_copy_in_str_strict(raw, upath, sizeof(raw));
    if (rc < 0)
        return rc;
    while (raw[raw_len])
        raw_len++;
    if (!raw_len) {
        if (trailing_slash)
            *trailing_slash = false;
        if (allow_empty) {
            out[0] = '\0';
            return 0;
        }
        return -ES_ENOENT;
    }
    if (trailing_slash)
        *trailing_slash = (raw_len > 1u && raw[raw_len - 1u] == '/');

    if (raw[0] == '/') {
        for (u32 i = 0; i <= raw_len; i++)
            combined[i] = raw[i];
    } else {
        char base[RT_NAME_PATH];
        u32 blen = 0;

        if (dirfd == ES_AT_FDCWD) {
            fs_copy_cwd(p, base, sizeof(base));
        } else {
            struct rt_open_file *file = rt_fd_get(p, dirfd, NULL);

            if (!file)
                return -ES_EBADF;
            if (!file->is_dir || !file->path[0]) {
                rt_fd_put(file);
                return -ES_ENOTDIR;
            }
            u32 k;

            for (k = 0; k + 1 < sizeof(base) && file->path[k]; k++)
                base[k] = file->path[k];
            base[k] = '\0';
            rt_fd_put(file);
        }
        while (base[blen])
            blen++;
        if (blen + 1u + raw_len >= sizeof(combined))
            return -ES_ENAMETOOLONG;
        for (u32 i = 0; i < blen; i++)
            combined[pos++] = base[i];
        combined[pos++] = '/';
        for (u32 i = 0; i <= raw_len; i++)
            combined[pos++] = raw[i];
    }

    out[0] = '/';
    out[1] = '\0';
    s = combined;
    for (;;) {
        const char *comp;
        u32 clen = 0;

        while (*s == '/')
            s++;
        if (!*s)
            break;
        comp = s;
        while (s[clen] && s[clen] != '/')
            clen++;
        s += clen;
        if (clen == 1u && comp[0] == '.')
            continue;
        if (clen == 2u && comp[0] == '.' && comp[1] == '.') {
            while (len > 1u && out[len - 1u] != '/')
                len--;
            if (len > 1u)
                len--;
            out[len] = '\0';
            continue;
        }
        if (len + (len > 1u ? 1u : 0u) + clen >= cap)
            return -ES_ENAMETOOLONG;
        if (len > 1u)
            out[len++] = '/';
        for (u32 i = 0; i < clen; i++)
            out[len++] = comp[i];
        out[len] = '\0';
    }
    return 0;
}

static int sys_copy_in_path(char *path, u64 user, u32 size)
{
    if (!rt_cur->proc)
        return -ES_EINVAL;
    return sys_resolve_path(rt_cur->proc, ES_AT_FDCWD, user, path, size,
                            false, NULL);
}

long sys_fdopen(u64 *frame)
{
    char kpath[48];
    struct rt_proc *p = rt_cur->proc;

    if (!p)
        return -ES_EINVAL;
    if (sys_copy_in_path(kpath, FR(0), sizeof(kpath)))
        return -ES_EFAULT;
    return rt_fd_open(p, kpath);
}

long sys_fdcreate(u64 *frame)
{
    char kpath[48];

    if (!rt_cur->proc)
        return -ES_EINVAL;
    if (sys_copy_in_path(kpath, FR(0), sizeof(kpath)))
        return -ES_EFAULT;
    return rt_fd_create(rt_cur->proc, kpath);
}

long sys_fdunlink(u64 *frame)
{
    char kpath[48];

    if (!rt_cur->proc)
        return -ES_EINVAL;
    if (sys_copy_in_path(kpath, FR(0), sizeof(kpath)))
        return -ES_EFAULT;
    return rt_fd_unlink(rt_cur->proc, kpath);
}

long sys_fddir(u64 *frame)
{
    char kpath[48];
    char *ub = (char *)FR(2);
    u32 ulen = (u32)FR(3);
    u32 n, z;
    long r;

    if (!rt_cur->proc || !ulen)
        return -ES_EINVAL;
    n = ulen < sizeof(kpath) ? ulen : (u32)sizeof(kpath);
    if (!sys_access_ok(ub, n))
        return -ES_EFAULT;
    for (z = 0; z < sizeof(kpath); z++)
        kpath[z] = 0;
    r = rt_fd_dir(rt_cur->proc, (int)FR(0), kpath, sizeof(kpath));
    kpath[n - 1] = '\0';
    if (rt_copy_to_user(ub, kpath, n))
        return -ES_EFAULT;
    return r;
}

long sys_fdclose(u64 *frame)
{
    if (!rt_cur->proc)
        return -ES_EINVAL;
    return rt_fd_close(rt_cur->proc, (int)FR(0));
}

long sys_fdread(u64 *frame)
{
    char *ub = (char *)FR(1);
    u32 len = (u32)FR(2);
    char kbuf[64];
    long r;

    if (!rt_cur->proc)
        return -ES_EINVAL;
    if (len > sizeof(kbuf))
        len = sizeof(kbuf);
    if (len && !sys_access_ok(ub, len))
        return -ES_EFAULT;
    r = rt_fd_read(rt_cur->proc, (int)FR(0), kbuf, len);
    if (r > 0 && rt_copy_to_user(ub, kbuf, (u64)r))
        return -ES_EFAULT;
    return r;
}

long sys_fdwrite(u64 *frame)
{
    const char *ub = (const char *)FR(1);
    u32 len = (u32)FR(2);
    char kbuf[44];

    if (!rt_cur->proc)
        return -ES_EINVAL;
    if (len > sizeof(kbuf))
        len = sizeof(kbuf);
    if (len && (!sys_access_ok(ub, len) || rt_copy_from_user(kbuf, ub, len)))
        return -ES_EFAULT;
    return rt_fd_write(rt_cur->proc, (int)FR(0), kbuf, len);
}

long sys_readv(u64 *frame)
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
    if (cnt && (!sys_access_ok(uiov, cnt * 16) ||
                rt_copy_from_user(iov, uiov, cnt * 16)))
        return -ES_EFAULT;
    for (i = 0; i < (u32)cnt; i++) {
        char *ub = (char *)iov[i * 2];
        u64 len = iov[i * 2 + 1];
        char kbuf[64];

        if (len == 0UL)
            continue;
        if (!sys_access_ok(ub, len))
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

long sys_writev(u64 *frame)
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
    if (cnt && (!sys_access_ok(uiov, cnt * 16) ||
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
            if (!sys_access_ok(ub + off, m) ||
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

long sys_ioctl(u64 *frame)
{
    /* TCGETS: the console already delivers raw, unbuffered input.
     * Report its fixed mode only for console descriptors (arm64 UAPI). */
    struct {
        u32 iflag, oflag, cflag, lflag;
        u8 line, cc[19];
    } term = { .cc = { [0] = 3, [2] = 127, [4] = 4, [6] = 1 } };
    struct rt_open_file *file;
    bool console;

    if (FR(1) != 0x5401)
        return -25;
    file = rt_fd_get_stdio(rt_cur->proc, (int)FR(0), &console);
    if (file)
        rt_fd_put(file);
    if (!console)
        return -25;
    return rt_copy_to_user((void *)FR(2), &term, sizeof(term)) ? -ES_EFAULT : 0;
}

long sys_lseek(u64 *frame)
{
    if (!rt_cur->proc)
        return -ES_EINVAL;
    if (FR(1) > 0xFFFFFFFFULL)
        return -ES_EINVAL;
    return rt_fd_seek_whence(rt_cur->proc, (int)FR(0), FR(1), (u32)FR(2));
}

long sys_openat(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    char kpath[RT_FD_DATA];
    u32 flags = (u32)FR(2);
    bool trailing = false, is_dir = false;
    bool want_write = (flags & ES_O_ACCMODE) != 0 || (flags & ES_O_TRUNC) != 0;
    bool want_dir = (flags & ES_O_DIRECTORY) != 0;
    int fd;
    long r;

    if (!p)
        return -ES_EINVAL;
    r = sys_resolve_path(p, (int)FR(0), FR(1), kpath, sizeof(kpath),
                         false, &trailing);
    if (r < 0)
        return r;
    if (trailing)
        want_dir = true;

    if (flags & ES_O_CREAT) {
        if (trailing)
            return -ES_EISDIR;
        if (flags & ES_O_EXCL) {
            if (rt_fd_fstatat(p, kpath, NULL, NULL) == 0)
                return -ES_EEXIST;
            return rt_fd_create_flags(p, kpath, flags, true);
        }
        fd = rt_fd_open_flags(p, kpath, flags, &is_dir);
        if (fd == -ES_ENOENT)
            return rt_fd_create_flags(p, kpath, flags, true);
        if (fd < 0)
            return fd;
    } else {
        fd = rt_fd_open_flags(p, kpath, flags, &is_dir);
        if (fd < 0)
            return fd;
    }

    if (is_dir && want_write) {
        rt_fd_close(p, fd);
        return -ES_EISDIR;
    }
    if (!is_dir && want_dir) {
        rt_fd_close(p, fd);
        return -ES_ENOTDIR;
    }
    if (!is_dir && (flags & ES_O_TRUNC)) {
        r = rt_fd_truncate(p, fd, 0u);
        if (r < 0) {
            rt_fd_close(p, fd);
            return r;
        }
    }
    return fd;
}

long sys_close(u64 *frame)
{
    if (!rt_cur->proc)
        return -ES_EINVAL;
    return rt_fd_close(rt_cur->proc, (int)FR(0));
}

long sys_getdents64(u64 *frame)
{
    char *ub = (char *)FR(1);
    u32 len = (u32)FR(2);

    if (!rt_cur->proc)
        return -ES_EINVAL;
    if (!len || !sys_access_ok(ub, len))
        return -ES_EFAULT;
    return rt_fd_getdents64(rt_cur->proc, (int)FR(0), ub, len);
}

struct es_stat {
    u64 dev, ino;
    u32 mode, nlink;
    u64 reserved[3];
    u64 size;
    u32 blksize, pad;
    u64 blocks, tail[7];
};

_Static_assert(sizeof(struct es_stat) == 128, "stat size");
_Static_assert(__builtin_offsetof(struct es_stat, blocks) == 64, "stat blocks");

static u64 es_path_ino(const char *path)
{
    u64 h = 14695981039346656037ULL;
    u32 i;

    if (!path || !path[0] || (path[0] == '/' && !path[1]))
        return 2ULL;
    for (i = 0; path[i]; i++) {
        h ^= (u64)(u8)path[i];
        h *= 1099511628211ULL;
    }
    return h ? h : 1ULL;
}

static void es_fill_stat(struct es_stat *st, u32 mode, u32 size, u64 ino)
{
    fd_zero(st, sizeof(*st));
    st->dev = 1;
    st->ino = ino;
    st->mode = mode;
    st->nlink = (mode & 0xF000u) == 0x4000u ? 2u : 1u;
    st->size = size;
    st->blksize = 4096u;
    st->blocks = ((u64)size + 511u) / 512u;
}

static long do_fstat(struct rt_proc *p, int fd, void *up)
{
    char path[RT_NAME_PATH];
    struct es_stat st;
    u32 mode = 0, size = 0;
    long r;
    u64 ino;

    if (!sys_access_ok(up, sizeof(st)))
        return -ES_EFAULT;
    r = rt_fd_fstat(p, fd, &mode, &size, path, sizeof(path));
    if (r < 0)
        return r;
    ino = path[0] ? es_path_ino(path) : (u64)((u32)fd + 1000u);
    es_fill_stat(&st, mode, size, ino);
    return rt_copy_to_user(up, &st, sizeof(st)) ? -ES_EFAULT : 0;
}

long sys_fstat(u64 *frame)
{
    if (!rt_cur->proc)
        return -ES_EINVAL;
    return do_fstat(rt_cur->proc, (int)FR(0), (void *)FR(1));
}

long sys_newfstatat(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    char kpath[RT_FD_DATA];
    struct es_stat st;
    void *up = (void *)FR(2);
    u32 flags = (u32)FR(3);
    u32 mode = 0, size = 0;
    long r;

    if (!p)
        return -ES_EINVAL;
    if (!sys_access_ok(up, sizeof(st)))
        return -ES_EFAULT;
    r = sys_resolve_path(p, (int)FR(0), FR(1), kpath, sizeof(kpath),
                         (flags & ES_AT_EMPTY_PATH) != 0, NULL);
    if (r < 0)
        return r;
    if (!kpath[0])
        return do_fstat(p, (int)FR(0), up);
    if ((r = rt_fd_fstatat(p, kpath, &mode, &size)) < 0)
        return r;
    es_fill_stat(&st, mode, size, es_path_ino(kpath));
    return rt_copy_to_user(up, &st, sizeof(st)) ? -ES_EFAULT : 0;
}

long sys_getcwd(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    char kcwd[RT_NAME_PATH];
    void *ubuf = (void *)FR(0);
    u64 size = FR(1);
    u32 len = 0;

    if (!p)
        return -ES_EINVAL;
    fs_copy_cwd(p, kcwd, sizeof(kcwd));
    while (kcwd[len])
        len++;
    len++;
    if (size < len)
        return -ES_ERANGE;
    if (!sys_access_ok(ubuf, len))
        return -ES_EFAULT;
    return rt_copy_to_user(ubuf, kcwd, len) ? -ES_EFAULT : (long)len;
}

long sys_chdir(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    char kpath[RT_FD_DATA];
    u32 mode = 0, size = 0;
    long r;

    if (!p)
        return -ES_EINVAL;
    r = sys_resolve_path(p, ES_AT_FDCWD, FR(0), kpath, sizeof(kpath),
                         false, NULL);
    if (r < 0)
        return r;
    r = rt_fd_fstatat(p, kpath, &mode, &size);
    if (r < 0)
        return r;
    if ((mode & 0xF000u) != 0x4000u)
        return -ES_ENOTDIR;
    fs_set_cwd(p, kpath);
    return 0;
}

long sys_fchdir(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    struct rt_open_file *file;
    char kpath[RT_NAME_PATH];
    u32 mode = 0, size = 0, i;
    long r;

    if (!p)
        return -ES_EINVAL;
    file = rt_fd_get(p, (int)FR(0), NULL);
    if (!file)
        return -ES_EBADF;
    if (!file->is_dir || !file->path[0]) {
        rt_fd_put(file);
        return -ES_ENOTDIR;
    }
    for (i = 0; i + 1 < sizeof(kpath) && file->path[i]; i++)
        kpath[i] = file->path[i];
    kpath[i] = '\0';
    rt_fd_put(file);

    r = rt_fd_fstatat(p, kpath, &mode, &size);
    if (r < 0)
        return r;
    if ((mode & 0xF000u) != 0x4000u)
        return -ES_ENOTDIR;
    fs_set_cwd(p, kpath);
    return 0;
}

long sys_mkdirat(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    char kpath[RT_FD_DATA];
    long r;

    if (!p)
        return -ES_EINVAL;
    r = sys_resolve_path(p, (int)FR(0), FR(1), kpath, sizeof(kpath),
                         false, NULL);
    if (r < 0)
        return r;
    return rt_fd_mkdir(p, kpath);
}

long sys_unlinkat(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    char kpath[RT_FD_DATA];
    u32 flags = (u32)FR(2);
    bool trailing = false;
    long r;

    if (!p)
        return -ES_EINVAL;
    if (flags & ~ES_AT_REMOVEDIR)
        return -ES_EINVAL;
    r = sys_resolve_path(p, (int)FR(0), FR(1), kpath, sizeof(kpath),
                         false, &trailing);
    if (r < 0)
        return r;
    if (trailing && !(flags & ES_AT_REMOVEDIR))
        return -ES_EISDIR;
    return rt_fd_unlink_flags(p, kpath, flags);
}

static long do_renameat(u64 *frame, u32 flags)
{
    struct rt_proc *p = rt_cur->proc;
    char oldp[RT_FD_DATA], newp[RT_FD_DATA];
    long r;

    if (!p)
        return -ES_EINVAL;
    r = sys_resolve_path(p, (int)FR(0), FR(1), oldp, sizeof(oldp),
                         false, NULL);
    if (r < 0)
        return r;
    r = sys_resolve_path(p, (int)FR(2), FR(3), newp, sizeof(newp),
                         false, NULL);
    if (r < 0)
        return r;
    return rt_fd_rename(p, oldp, newp, flags);
}

long sys_renameat(u64 *frame)
{
    return do_renameat(frame, 0u);
}

long sys_renameat2(u64 *frame)
{
    return do_renameat(frame, (u32)FR(4));
}

long sys_ftruncate(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;

    if (!p)
        return -ES_EINVAL;
    if ((long)FR(1) < 0 || FR(1) > 4096ULL)
        return -ES_EINVAL;
    return rt_fd_truncate(p, (int)FR(0), (u32)FR(1));
}

long sys_faccessat(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    char kpath[RT_FD_DATA];
    u32 mode = (u32)FR(2);
    u32 st_mode = 0;
    long r;

    if (!p)
        return -ES_EINVAL;
    if (mode & ~7u)
        return -ES_EINVAL;
    r = sys_resolve_path(p, (int)FR(0), FR(1), kpath, sizeof(kpath),
                         false, NULL);
    if (r < 0)
        return r;
    if (rt_ramfs_is_core_path(kpath) && (p->caps & CAP_USER) != CAP_USER)
        return -ES_EPERM;
    r = rt_fd_fstatat(p, kpath, &st_mode, NULL);
    return r < 0 ? r : 0;
}

long sys_faccessat2(u64 *frame)
{
    u32 flags = (u32)FR(3);

    if (flags & ~(ES_AT_EACCESS | ES_AT_SYMLINK_NOFOLLOW))
        return -ES_EINVAL;
    return sys_faccessat(frame);
}

long sys_fchmodat(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    char kpath[RT_FD_DATA];
    long r;

    if (!p)
        return -ES_EINVAL;
    r = sys_resolve_path(p, (int)FR(0), FR(1), kpath, sizeof(kpath),
                         false, NULL);
    if (r < 0)
        return r;
    if (rt_ramfs_is_core_path(kpath) && (p->caps & CAP_USER) != CAP_USER)
        return -ES_EPERM;
    r = rt_fd_fstatat(p, kpath, NULL, NULL);
    return r < 0 ? r : 0;
}

long sys_utimensat(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    char kpath[RT_FD_DATA];
    long r;

    if (!p)
        return -ES_EINVAL;
    if (FR(2) && !sys_access_ok((const void *)FR(2), 32))
        return -ES_EFAULT;
    if (!FR(1)) {
        struct rt_open_file *file = rt_fd_get(p, (int)FR(0), NULL);

        if (!file)
            return -ES_EBADF;
        rt_fd_put(file);
        return 0;
    }
    r = sys_resolve_path(p, (int)FR(0), FR(1), kpath, sizeof(kpath),
                         false, NULL);
    if (r < 0)
        return r;
    if (rt_ramfs_is_core_path(kpath) && (p->caps & CAP_USER) != CAP_USER)
        return -ES_EPERM;
    r = rt_fd_fstatat(p, kpath, NULL, NULL);
    return r < 0 ? r : 0;
}

long sys_umask(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    u64 d;
    u32 old;

    if (!p)
        return -ES_EINVAL;
    d = rt_spin_lock(&p->fd_lock);
    old = p->umask;
    p->umask = (u32)(FR(0) & 0777u);
    rt_spin_unlock(&p->fd_lock, d);
    return (long)old;
}

long sys_sync(u64 *frame)
{
    (void)frame;
    return 0;
}

long sys_dup(u64 *frame)
{
    if (!rt_cur->proc)
        return -ES_EINVAL;
    return rt_fd_cloexec(rt_cur->proc, (int)FR(0), ES_F_DUPFD, 0);
}

long sys_dup3(u64 *frame)
{
    if (!rt_cur->proc)
        return -ES_EINVAL;
    return rt_fd_dup3(rt_cur->proc, (int)FR(0), (int)FR(1), FR(2));
}

long sys_fcntl(u64 *frame)
{
    return rt_fd_cloexec(rt_cur->proc, (int)FR(0), (long)FR(1), FR(2));
}

long sys_ppoll(u64 *frame)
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
    if (sys_copy_from_user_checked(kfds, (const void *)ufds,
                               (u64)n * sizeof(kfds[0])))
        return -ES_EFAULT;
    if (ts) {
        u64 kts[2];

        if (sys_copy_from_user_checked(kts, (const void *)ts, sizeof(kts)))
            return -ES_EFAULT;
        if (sys_ts_to_ticks_ceil(kts, &timeout))
            return -ES_EINVAL;
        start = rt_ticks;
    }
    for (;;) {
        sys_console_check(frame);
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

long sys_socket(u64 *frame)
{
    if (!rt_cur->proc)
        return -ES_EINVAL;
    if (FR(0) == 2) {
        if (FR(1) == 3 && !(rt_cur->proc->caps & CAP_NET_RAW))
            return -ES_EPERM;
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
    if (sys_copy_from_user_checked(&family, uaddr, sizeof(family)))
        return -ES_EFAULT;
    if (family != 1)
        return -ES_EAFNOSUPPORT;
    pathlen = addrlen - sizeof(family);
    for (i = 0; i < sizeof(kpath) && i < pathlen; i++) {
        if (sys_copy_from_user_checked(&kpath[i], uaddr + sizeof(family) + i, 1))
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
    if (!sys_access_ok(user, sizeof(*addr)) ||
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

long sys_bind(u64 *frame)
{
    struct rt_open_file *file = rt_fd_get(rt_cur->proc, (int)FR(0), NULL);
    long status;

    if (!file)
        return rt_cur->proc ? -ES_EBADF : -ES_EINVAL;
    status = sys_bind_file(frame, file);
    rt_fd_put(file);
    return status;
}

long sys_listen(u64 *frame)
{
    if (!rt_cur->proc)
        return -ES_EINVAL;
    return rt_fd_listen(rt_cur->proc, (int)FR(0), (long)FR(1));
}

long sys_accept(u64 *frame)
{
    (void)frame;
    if (!rt_cur->proc)
        return -ES_EINVAL;
    return rt_fd_accept(rt_cur->proc, (int)FR(0));
}

long sys_connect(u64 *frame)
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
    if (len && (!sys_access_ok(buf, len) || rt_copy_from_user(req.data, buf, len)))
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
    if (req.a && !sys_access_ok(buf, req.a))
        return -ES_EFAULT;
    if (addr) {
        if (!sys_access_ok(addrlen, sizeof(supplied)) ||
            rt_copy_from_user(&supplied, addrlen, sizeof(supplied)))
            return -ES_EFAULT;
        if (supplied > size)
            supplied = size;
        if (supplied && !sys_access_ok(addr, supplied))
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
    if (len && sys_copy_from_user_checked(kbuf, ub, len))
        return -ES_EFAULT;
    return rt_fd_write_file(file, kbuf, (u32)len);
}

long sys_sendto(u64 *frame)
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
    if (!sys_access_ok(ub, len))
        return -ES_EFAULT;
    r = rt_fd_read_file(file, kbuf, (u32)len);
    if (r <= 0)
        return r;
    if (rt_copy_to_user(ub, kbuf, (u64)r))
        return -ES_EFAULT;
    return r;
}

long sys_recvfrom(u64 *frame)
{
    struct rt_open_file *file = rt_fd_get(rt_cur->proc, (int)FR(0), NULL);
    long status;

    if (!file)
        return -ES_EBADF;
    status = sys_recvfrom_file(frame, file);
    rt_fd_put(file);
    return status;
}

long sys_shutdown(u64 *frame)
{
    if (!rt_cur->proc)
        return -ES_EINVAL;
    return rt_fd_shutdown(rt_cur->proc, (int)FR(0), (long)FR(1));
}
