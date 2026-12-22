/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"

struct rt_shm_seg {
    u32 used;
    u32 npages;
    u32 refs;
    u64 pa[RT_SHM_SEG_PAGES];
};

static struct rt_shm_seg shm_tab[RT_SHM_MAX];

static struct rt_shm_seg *seg_of(long seg)
{
    if (seg < 1 || seg > RT_SHM_MAX || !shm_tab[seg - 1].used)
        return NULL;
    return &shm_tab[seg - 1];
}

static void shm_zero_page(u64 pa)
{
    u64 *p = (u64 *)(unsigned long)pa;
    u32 i;

    for (i = 0; i < 4096 / 8; i++)
        p[i] = 0;
}

long rt_shm_create(u32 len_bytes)
{
    u32 pages = (len_bytes + 4095u) / 4096u;
    struct rt_shm_seg *s = NULL;
    u32 i;

    if (!pages || pages > RT_SHM_SEG_PAGES)
        return -22;
    for (i = 0; i < RT_SHM_MAX; i++) {
        if (!shm_tab[i].used) {
            s = &shm_tab[i];
            break;
        }
    }
    if (!s)
        return -12;
    for (i = 0; i < pages; i++) {
        u64 pa = rt_as_page_alloc();

        if (!pa) {
            while (i--)
                rt_as_page_free(s->pa[i]);
            return -12;
        }
        s->pa[i] = pa;
        shm_zero_page(pa);
    }
    s->used = 1;
    s->npages = pages;
    s->refs = 0;
    return (long)(s - shm_tab) + 1;
}

long rt_shm_attach(struct rt_proc *p, long seg, u64 va)
{
    struct rt_shm_seg *s = seg_of(seg);
    u64 base;
    u32 i;

    if (!s || !p)
        return -22;
    if (va)
        return -22;
    base = RT_XSPACE_BASE + ((u64)(seg - 1) * RT_XSPACE_SPAN);
    {
        u32 j;

        for (j = 0; j < p->nvma; j++)
            if (p->vma[j].pool == 2 && p->vma[j].shm_id == (u32)seg)
                return -17;
    }
    if (p->nvma >= RT_AS_VMA_MAX)
        return -12;
    /* Only committed VMAs own a reference for detach and exit. */
    for (i = 0; i < s->npages; i++)
        if (rt_as_map_user(p, base + (u64)i * 4096, s->pa[i]) < 0)
            goto rollback;
    if (rt_as_declare_shm(p, base, base + (u64)s->npages * 4096,
                          (u32)seg) < 0)
        goto rollback;
    s->refs++;
    return (long)base;

rollback:
    if (i)
        rt_as_shm_clear(p, base, base + (u64)i * 4096);
    return -12;
}

long rt_shm_detach(struct rt_proc *p, long seg)
{
    struct rt_shm_seg *s = seg_of(seg);
    u32 i;

    if (!s || !p)
        return -22;
    for (i = 0; i < p->nvma; i++) {
        if (p->vma[i].pool == 2 && p->vma[i].shm_id == (u32)seg) {
            rt_as_shm_clear(p, p->vma[i].start, p->vma[i].end);
            for (; i + 1 < p->nvma; i++)
                p->vma[i] = p->vma[i + 1];
            p->nvma--;
            s->refs--;
            return 0;
        }
    }
    return -22;
}

long rt_shm_destroy(long seg)
{
    struct rt_shm_seg *s = seg_of(seg);
    u32 i;

    if (!s)
        return -22;
    if (s->refs)
        return -16;
    for (i = 0; i < s->npages; i++)
        rt_as_page_free(s->pa[i]);
    s->used = 0;
    return 0;
}

int rt_shm_pfault(struct rt_proc *p, u64 va, u32 shm_id)
{
    struct rt_shm_seg *s = seg_of((long)shm_id);

    if (!s || !p)
        return -1;
    return rt_as_map_user(p, va, s->pa[(va - (RT_XSPACE_BASE +
           (u64)(shm_id - 1) * RT_XSPACE_SPAN)) >> 12]);
}

void rt_shm_fork(struct rt_proc *child)
{
    u32 i, k;

    for (i = 0; i < child->nvma; i++) {
        struct rt_shm_seg *s;

        if (child->vma[i].pool != 2)
            continue;
        s = seg_of((long)child->vma[i].shm_id);
        if (!s)
            continue;
        for (k = 0; k < s->npages; k++)
            rt_as_map_user(child, child->vma[i].start + (u64)k * 4096,
                           s->pa[k]);
        s->refs++;
    }
}

void rt_shm_exit(struct rt_proc *p)
{
    u32 i;

    for (i = 0; i < p->nvma; i++)
        if (p->vma[i].pool == 2) {
            struct rt_shm_seg *s = seg_of((long)p->vma[i].shm_id);

            if (s && s->refs)
                s->refs--;
        }
}
