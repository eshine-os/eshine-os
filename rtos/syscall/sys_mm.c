/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "sys_internal.h"

int sys_mmap_prot_ok(u64 prot)
{
    const u64 wx = ES_PROT_WRITE | ES_PROT_EXEC;

    return prot <= (ES_PROT_READ | wx) && (prot & wx) != wx;
}

#define MMAP_FILE_MAX_PAGES 32u

static long sys_mmap_file(struct rt_proc *p, u64 hint, u64 len, u32 prot,
                          u32 flags, long sfd, u64 offset)
{
    u64 pages[MMAP_FILE_MAX_PAGES];
    u64 aligned;
    u32 npages, filled = 0;
    long rc;

    if (prot & ES_PROT_WRITE)
        return -ES_EACCES;
    if (sfd < 0 || sfd >= (long)RT_FD_MAX)
        return -ES_EBADF;
    if ((offset & 4095UL) || offset > 0x7FFFFFFFUL)
        return -ES_EINVAL;
    if (len > MMAP_FILE_MAX_PAGES * 4096UL)
        return -ES_ENOMEM;
    aligned = (len + 4095UL) & ~4095UL;
    npages = (u32)(aligned / 4096UL);
    if (offset + aligned > 0x7FFFFFFFUL)
        return -ES_EINVAL;
    for (u32 i = 0; i < npages; i++) {
        u64 pg = rt_as_page_alloc();

        if (!pg) {
            rc = -ES_ENOMEM;
            goto fail;
        }
        pages[filled++] = pg;
        rc = rt_fd_ramfs_mmap_page(p, (int)sfd,
                                   (u32)(offset + (u64)i * 4096UL),
                                   pg, i == 0);
        if (rc < 0)
            goto fail;
    }
    rc = rt_as_mmap_file_pages(p, hint, aligned, prot, flags, pages, npages);
    if (rc < 0)
        goto fail;
    return rc;

fail:
    for (u32 i = 0; i < filled; i++)
        rt_as_page_free(pages[i]);
    return rc;
}

long sys_mmap(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    u64 hint = FR(0);
    u64 len = FR(1);
    u64 prot = FR(2);
    u64 flags = FR(3);
    long fd = (long)FR(4);
    u64 offset = FR(5);

    if (!p || !len || !sys_mmap_prot_ok(prot))
        return -ES_EINVAL;
    if (!(p->caps & CAP_MM))
        return -1;
    /* Backward-compatible 3-argument callers pass flags == 0. */
    if (flags == 0) {
        flags = ES_MAP_PRIVATE | ES_MAP_ANONYMOUS;
        fd = -1;
        offset = 0;
    } else {
        u64 share = flags & (ES_MAP_SHARED | ES_MAP_PRIVATE);

        if ((flags & ~ES_MAP_ALLOWED) ||
            (share != ES_MAP_SHARED && share != ES_MAP_PRIVATE))
            return -ES_EINVAL;
    }
    if (flags & ES_MAP_ANONYMOUS)
        return rt_as_mmap_flags(p, hint, len, (u32)prot, (u32)flags);
    return sys_mmap_file(p, hint, len, (u32)prot, (u32)flags, fd, offset);
}

long sys_mprotect(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    u64 prot = FR(2);
    int rc;

    if (!p || !sys_mmap_prot_ok(prot))
        return -ES_EINVAL;
    if (!(p->caps & CAP_MM))
        return -1;
    if (!FR(1))
        return 0;
    rc = rt_as_mprotect(p, FR(0), FR(1), (u32)prot);
    if (rc == -ES_EACCES)
        return -ES_EACCES;
    if (rc < 0)
        return -ES_EINVAL;
    return 0;
}

long sys_munmap(u64 *frame)
{
    if (!rt_cur->proc ||
        rt_as_munmap(rt_cur->proc, FR(0), FR(1)) < 0)
        return -ES_EINVAL;
    return 0;
}

long sys_shm_create(u64 *frame)
{
    if (!rt_cur->proc)
        return -ES_EINVAL;
    if (!(rt_cur->proc->caps & CAP_MM))
        return -1;
    return rt_shm_create((u32)FR(0));
}

long sys_shm_attach(u64 *frame)
{
    if (!rt_cur->proc)
        return -ES_EINVAL;
    return rt_shm_attach(rt_cur->proc, (long)FR(0), FR(1));
}

long sys_shm_detach(u64 *frame)
{
    if (!rt_cur->proc)
        return -ES_EINVAL;
    return rt_shm_detach(rt_cur->proc, (long)FR(0));
}

long sys_shm_destroy(u64 *frame)
{
    return rt_shm_destroy((long)FR(0));
}

long sys_brk(u64 *frame)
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
