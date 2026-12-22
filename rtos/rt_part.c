/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"

#define RT_CPART_WIN    20u
#define ES_EAGAIN       11
#define ES_ENOMEM       12

#define RT_CPART_MAX    4u
#define RT_MPART_MAX    4u

struct rt_cpart {
    u32 used;
    char name[8];
    u32 budget_pct;
    long credit;
    u32 nthrottle;
    u32 nsteal;
};

struct rt_mpart {
    u32 used;
    char name[8];
    u32 max_pages;
    u32 cur_pages;
};

static struct rt_cpart cparts[RT_CPART_MAX];
static u64 cpart_win_base;

static void part_name(char *dst, const char *src, u32 n)
{
    u32 i;

    for (i = 0; i + 1 < n && src[i]; i++)
        dst[i] = src[i];
    dst[i] = '\0';
}
static struct rt_mpart mparts[RT_MPART_MAX];

void rt_cpart_init(void)
{
    cparts[0].used = 1;
    cparts[0].budget_pct = 100;
    cparts[0].credit = (long)RT_CPART_WIN;
    part_name(cparts[0].name, "system", sizeof(cparts[0].name));
    cpart_win_base = (rt_ticks / RT_CPART_WIN) * RT_CPART_WIN;
}

int rt_cpart_alloc(const char *name, u32 pct)
{
    u32 i;

    if (!name || pct == 0 || pct >= 100 ||
        cparts[0].budget_pct < pct)
        return -ES_EINVAL;
    for (i = 1; i < RT_CPART_MAX; i++)
        if (!cparts[i].used)
            break;
    if (i == RT_CPART_MAX)
        return -ES_EAGAIN;
    cparts[0].budget_pct -= pct;
    cparts[i].used = 1;
    cparts[i].budget_pct = pct;
    cparts[i].credit = (long)(pct * RT_CPART_WIN / 100);
    part_name(cparts[i].name, name, sizeof(cparts[i].name));
    return (int)i;
}

void rt_cpart_join(u32 id, rt_task_t *t)
{
    if (t && id < RT_CPART_MAX && cparts[id].used)
        t->cpart = id;
}

int rt_cpart_tick(rt_task_t *t)
{
    u32 i, id;
    struct rt_cpart *cp;

    if (!t || !rt_task_in_pool(t))
        return 0;
    /* Coalesced ticks can skip a window boundary. Check elapsed time. */
    if (rt_ticks - cpart_win_base >= RT_CPART_WIN) {
        cpart_win_base += RT_CPART_WIN *
            ((rt_ticks - cpart_win_base) / RT_CPART_WIN);
        for (i = 0; i < RT_CPART_MAX; i++)
            if (cparts[i].used)
                cparts[i].credit =
                    (long)(cparts[i].budget_pct * RT_CPART_WIN / 100);
    }
    id = t->cpart;
    cp = &cparts[id];
    /* Leave the system partition unthrottled so servers can always run. */
    if (id == 0)
        return 0;
    cp->credit--;
    if (cp->credit >= 0)
        return 0;
    {
        unsigned int idx = 0;
        rt_task_t *o;

        while ((o = rt_ps_next(&idx)) != NULL) {
            if (o == t || o == rt_idle_task(0))
                continue;
            if (o->state == RT_READY || o->state == RT_RUN)
                goto throttle;
        }
        cp->credit++;
        cp->nsteal++;
        return 0;
    }
throttle:
    cp->nthrottle++;
    t->wake_tick = (rt_ticks / RT_CPART_WIN + 1) * RT_CPART_WIN;
    t->wait_src = RT_WSRC_SLEEP;
    rt_rdy_leave(t, RT_SLEEP);
    return 1;
}

void rt_cpart_show(void)
{
    u32 i;

    for (i = 0; i < RT_CPART_MAX; i++) {
        if (!cparts[i].used)
            continue;
        rt_puts("  cpart ");
        rt_puts(cparts[i].name);
        rt_puts_u64(" budget ", cparts[i].budget_pct, "%");
        if (cparts[i].credit < 0)
            rt_puts_u64(" credit -", (u64)-(u64)cparts[i].credit, "\n");
        else
            rt_puts_u64(" credit ", (u64)cparts[i].credit, "\n");
    }
}

int rt_mpart_alloc(const char *name, u32 max_pages)
{
    u32 i;

    if (!name || max_pages == 0)
        return -ES_EINVAL;
    for (i = 0; i < RT_MPART_MAX; i++)
        if (!mparts[i].used)
            break;
    if (i == RT_MPART_MAX)
        return -ES_EAGAIN;
    mparts[i].used = 1;
    mparts[i].max_pages = max_pages;
    mparts[i].cur_pages = 0;
    part_name(mparts[i].name, name, sizeof(mparts[i].name));
    return (int)i;
}

void rt_mpart_attach(struct rt_proc *p, int id)
{
    if (p && id >= 0 && (u32)id < RT_MPART_MAX && mparts[id].used)
        p->mpart = id;
}

int rt_mpart_charge(struct rt_proc *p, u32 npages)
{
    struct rt_mpart *m;

    if (!p || p->mpart < 0 || npages == 0)
        return 0;
    m = &mparts[p->mpart];
    if (m->cur_pages + npages > m->max_pages)
        return -ES_ENOMEM;
    m->cur_pages += npages;
    p->mpart_pages += npages;
    return 0;
}

void rt_mpart_uncharge(struct rt_proc *p, u32 npages)
{
    struct rt_mpart *m;

    if (!p || p->mpart < 0 || npages == 0)
        return;
    m = &mparts[p->mpart];
    m->cur_pages = m->cur_pages >= npages ? m->cur_pages - npages : 0;
    p->mpart_pages = p->mpart_pages >= npages ? p->mpart_pages - npages : 0;
}

void rt_mpart_exit_all(struct rt_proc *p)
{
    if (p && p->mpart >= 0) {
        rt_mpart_uncharge(p, p->mpart_pages);
        p->mpart = -1;
    }
}

u32 rt_cpart_used(void)
{
    u32 i, n = 0;

    for (i = 0; i < RT_CPART_MAX; i++)
        if (cparts[i].used)
            n++;
    return n;
}

u32 rt_mpart_used(void)
{
    u32 i, n = 0;

    for (i = 0; i < RT_MPART_MAX; i++)
        if (mparts[i].used)
            n++;
    return n;
}

void rt_mpart_show(void)
{
    u32 i;

    for (i = 0; i < RT_MPART_MAX; i++) {
        if (!mparts[i].used)
            continue;
        rt_puts("  mpart ");
        rt_puts(mparts[i].name);
        rt_puts_u64(" cur ", mparts[i].cur_pages, "/");
        rt_puts_u64("", mparts[i].max_pages, "p\n");
    }
}

void rt_cpart_free(int id)
{
    if (id > 0 && (u32)id < RT_CPART_MAX && cparts[id].used) {
        cparts[0].budget_pct += cparts[id].budget_pct;
        cparts[id].used = 0;
        cparts[id].budget_pct = 0;
    }
}

void rt_mpart_free(int id)
{
    if (id >= 0 && (u32)id < RT_MPART_MAX && mparts[id].used) {
        mparts[id].used = 0;
        mparts[id].max_pages = 0;
        mparts[id].cur_pages = 0;
    }
}

struct aps_arg {
    volatile u32 run;
    volatile u32 solo;
    u32 cnt;
};

static struct aps_arg aps_a, aps_b;

static void aps_busy(void *arg)
{
    struct aps_arg *a = arg;
    u64 last = rt_ticks;

    while (a->run) {
        if (rt_ticks != last) {
            last = rt_ticks;
            a->cnt++;
            if (a->solo && last % RT_CPART_WIN == 1) {
                rt_sleep_ticks(1);
                last = rt_ticks;
            }
        }
    }
    rt_task_exit();
}

void rt_aps_demo(void)
{
    int id;
    rt_task_t *ta, *tb;
    u32 a1, b1, share, ca0, a2, nth, nst;

    id = rt_cpart_alloc("demoA", 20);
    if (id < 0) {
        rt_puts("aps: cpart alloc FAIL\n");
        return;
    }
    cparts[id].nthrottle = 0;
    cparts[id].nsteal = 0;
    rt_puts("aps: ph1 alloc ok\n");
    rt_sleep_ticks(RT_CPART_WIN - (rt_ticks % RT_CPART_WIN));
    rt_puts("aps: ph2 win ok\n");
    aps_a.run = 1;
    aps_a.solo = 0;
    aps_a.cnt = 0;
    aps_b.run = 1;
    aps_b.cnt = 0;
    ta = rt_task_create("apsa", aps_busy, &aps_a, 6);
    tb = rt_task_create("apsb", aps_busy, &aps_b, 6);
    if (!ta || !tb) {
        rt_puts("aps: task spawn FAIL\n");
        aps_a.run = 0;
        aps_b.run = 0;
        rt_cpart_free(id);
        return;
    }
    rt_cpart_join((u32)id, ta);
    rt_puts("aps: ph3 tasks ok\n");
    rt_sleep_ticks(2 * RT_CPART_WIN);
    rt_puts("aps: ph4 window ok\n");
    aps_b.run = 0;
    a1 = aps_a.cnt;
    b1 = aps_b.cnt;
    share = (a1 + b1) ? a1 * 100 / (a1 + b1) : 0;
    nth = cparts[id].nthrottle;
    rt_puts_u64("aps: contend a=", a1, "");
    rt_puts_u64(" b=", b1, "");
    rt_puts_u64(" share=", share, "%");
    rt_puts_u64(" A-throttled=", nth, nth ? "x ok\n" : "x FAIL\n");
    aps_a.solo = 1;
    rt_sleep_ticks(5);
    ca0 = aps_a.cnt;
    nst = cparts[id].nsteal;
    rt_sleep_ticks(45);
    aps_a.run = 0;
    a2 = aps_a.cnt - ca0;
    nst = cparts[id].nsteal - nst;
    rt_puts_u64("aps: solo a=", a2, " of 45");
    rt_puts_u64(" A-steals=", nst, nst ? "x ok\n" : "x FAIL\n");
    rt_cpart_show();
    rt_cpart_free(id);
}
