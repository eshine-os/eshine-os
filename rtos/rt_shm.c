/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"

enum shm_state { SHM_FREE, SHM_RESERVED, SHM_LIVE };
static unsigned long shm_lock;

struct rt_shm_seg {
    enum shm_state state;
    u32 npages;
    u32 refs;
    u64 pa[RT_SHM_SEG_PAGES];
};

static struct rt_shm_seg shm_tab[RT_SHM_MAX];

static struct rt_shm_seg *seg_of(long seg)
{
    if (seg < 1 || seg > RT_SHM_MAX || shm_tab[seg - 1].state != SHM_LIVE)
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
    u64 d = rt_spin_lock(&shm_lock);
    for (i = 0; i < RT_SHM_MAX; i++) {
        if (shm_tab[i].state == SHM_FREE) {
            shm_tab[i].state = SHM_RESERVED;
            s = &shm_tab[i];
            break;
        }
    }
    rt_spin_unlock(&shm_lock, d);
    if (!s)
        return -12;
    for (i = 0; i < pages; i++) {
        u64 pa = rt_as_page_alloc();

        if (!pa) {
            while (i--)
                rt_as_page_free(s->pa[i]);
            d = rt_spin_lock(&shm_lock);
            s->state = SHM_FREE;
            rt_spin_unlock(&shm_lock, d);
            return -12;
        }
        s->pa[i] = pa;
        shm_zero_page(pa);
    }
    d = rt_spin_lock(&shm_lock);
    s->state = SHM_LIVE;
    s->npages = pages;
    s->refs = 0;
    rt_spin_unlock(&shm_lock, d);
    return (long)(s - shm_tab) + 1;
}

long rt_shm_attach(struct rt_proc *p, long seg, u64 va)
{
    u64 d = rt_spin_lock(&shm_lock);
    struct rt_shm_seg *s = seg_of(seg);

    if (!s || !p || va) {
        rt_spin_unlock(&shm_lock, d);
        return -ES_EINVAL;
    }
    s->refs++;
    rt_spin_unlock(&shm_lock, d);
    long result = rt_as_attach_shm(p, (u32)seg, s->pa, s->npages);

    if (result < 0)
        rt_shm_put((u32)seg);
    return result;
}

void rt_shm_put(u32 id)
{
    u64 d = rt_spin_lock(&shm_lock);
    struct rt_shm_seg *s = seg_of(id);

    if (s && s->refs)
        s->refs--;
    rt_spin_unlock(&shm_lock, d);
}

long rt_shm_detach(struct rt_proc *p, long seg)
{
    if (!p || seg < 1 || seg > RT_SHM_MAX || rt_as_detach_shm(p, (u32)seg))
        return -ES_EINVAL;
    rt_shm_put((u32)seg);
    return 0;
}

long rt_shm_destroy(long seg)
{
    u64 d = rt_spin_lock(&shm_lock);
    struct rt_shm_seg *s = seg_of(seg);

    if (!s || s->refs) {
        rt_spin_unlock(&shm_lock, d);
        return s ? -16 : -ES_EINVAL;
    }
    s->state = SHM_RESERVED;
    rt_spin_unlock(&shm_lock, d);
    for (u32 i = 0; i < s->npages; i++)
        rt_as_page_free(s->pa[i]);
    d = rt_spin_lock(&shm_lock);
    s->state = SHM_FREE;
    rt_spin_unlock(&shm_lock, d);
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
