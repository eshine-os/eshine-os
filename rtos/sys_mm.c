/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "sys_internal.h"

int sys_mmap_prot_ok(u64 prot)
{
    const u64 wx = ES_PROT_WRITE | ES_PROT_EXEC;

    return prot <= (ES_PROT_READ | wx) && (prot & wx) != wx;
}

long sys_mmap(u64 *frame)
{
    u64 hint = FR(0);
    u64 len = FR(1);
    u64 prot = FR(2);
    u64 va;

    if (!rt_cur->proc || !len || !sys_mmap_prot_ok(prot))
        return -ES_EINVAL;
    if (!(rt_cur->proc->caps & CAP_MM))
        return -1;
    va = rt_as_mmap_prot(rt_cur->proc, hint, len, (u32)prot);
    return va ? (long)va : -ES_ENOMEM;
}

long sys_mprotect(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    u64 prot = FR(2);

    if (!p || !sys_mmap_prot_ok(prot))
        return -ES_EINVAL;
    if (!(p->caps & CAP_MM))
        return -1;
    if (!FR(1))
        return 0;
    if (rt_as_mprotect(p, FR(0), FR(1), (u32)prot) < 0)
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
