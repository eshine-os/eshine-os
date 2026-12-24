/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"

#define RT_CPART_WIN    20u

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
static unsigned long cpart_lock, mpart_lock;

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

static int cpart_alloc_locked(const char *name, u32 pct)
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
    cparts[i].nthrottle = 0;
    cparts[i].nsteal = 0;
    cparts[i].used = 1;
    cparts[i].budget_pct = pct;
    cparts[i].credit = (long)(pct * RT_CPART_WIN / 100);
    part_name(cparts[i].name, name, sizeof(cparts[i].name));
    return (int)i;
}

int rt_cpart_alloc(const char *name, u32 pct)
{
    u64 d = rt_spin_lock(&cpart_lock);
    int rc = cpart_alloc_locked(name, pct);

    rt_spin_unlock(&cpart_lock, d);
    return rc;
}

static void cpart_join_locked(u32 id, rt_task_t *t)
{
    if (t && id < RT_CPART_MAX && cparts[id].used)
        t->cpart = id;
}

void rt_cpart_join(u32 id, rt_task_t *t)
{
    u64 d = rt_spin_lock(&cpart_lock);
    cpart_join_locked(id, t);

    rt_spin_unlock(&cpart_lock, d);
}

static int cpart_tick_locked(rt_task_t *t)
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
    if (id >= RT_CPART_MAX || !cparts[id].used)
        return 0;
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
    return 1;
}

int rt_cpart_tick(rt_task_t *t)
{
    u64 d = rt_spin_lock(&cpart_lock);
    int rc = cpart_tick_locked(t);

    rt_spin_unlock(&cpart_lock, d);
    if (rc)
        rt_rdy_leave(t, RT_SLEEP);
    return rc;
}

void rt_cpart_show(void)
{
    u32 i;

    for (i = 0; i < RT_CPART_MAX; i++) {
        u64 d = rt_spin_lock(&cpart_lock);
        struct rt_cpart part = cparts[i];

        rt_spin_unlock(&cpart_lock, d);
        if (!part.used)
            continue;
        rt_puts("  cpart ");
        rt_puts(part.name);
        rt_puts_u64(" budget ", part.budget_pct, "%");
        if (part.credit < 0)
            rt_puts_u64(" credit -", (u64)-(u64)part.credit, "\n");
        else
            rt_puts_u64(" credit ", (u64)part.credit, "\n");
    }
}

static int mpart_alloc_locked(const char *name, u32 max_pages)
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

int rt_mpart_alloc(const char *name, u32 max_pages)
{
    u64 d = rt_spin_lock(&mpart_lock);
    int rc = mpart_alloc_locked(name, max_pages);

    rt_spin_unlock(&mpart_lock, d);
    return rc;
}

static void mpart_attach_locked(struct rt_proc *p, int id)
{
    if (p && id >= 0 && (u32)id < RT_MPART_MAX && mparts[id].used)
        p->mpart = id;
}

void rt_mpart_attach(struct rt_proc *p, int id)
{
    u64 d = rt_spin_lock(&mpart_lock);
    mpart_attach_locked(p, id);

    rt_spin_unlock(&mpart_lock, d);
}

static int mpart_charge_locked(struct rt_proc *p, u32 npages)
{
    struct rt_mpart *m;

    if (!p || p->mpart < 0 || npages == 0)
        return 0;
    m = &mparts[p->mpart];
    if (npages > m->max_pages - m->cur_pages)
        return -ES_ENOMEM;
    m->cur_pages += npages;
    p->mpart_pages += npages;
    return 0;
}

int rt_mpart_charge(struct rt_proc *p, u32 npages)
{
    u64 d = rt_spin_lock(&mpart_lock);
    int rc = mpart_charge_locked(p, npages);

    rt_spin_unlock(&mpart_lock, d);
    return rc;
}

static void mpart_uncharge_locked(struct rt_proc *p, u32 npages)
{
    struct rt_mpart *m;

    if (!p || p->mpart < 0 || npages == 0)
        return;
    m = &mparts[p->mpart];
    m->cur_pages = m->cur_pages >= npages ? m->cur_pages - npages : 0;
    p->mpart_pages = p->mpart_pages >= npages ? p->mpart_pages - npages : 0;
}

void rt_mpart_uncharge(struct rt_proc *p, u32 npages)
{
    u64 d = rt_spin_lock(&mpart_lock);
    mpart_uncharge_locked(p, npages);

    rt_spin_unlock(&mpart_lock, d);
}

static void mpart_exit_all_locked(struct rt_proc *p)
{
    if (p && p->mpart >= 0) {
        mpart_uncharge_locked(p, p->mpart_pages);
        p->mpart = -1;
    }
}

void rt_mpart_exit_all(struct rt_proc *p)
{
    u64 d = rt_spin_lock(&mpart_lock);
    mpart_exit_all_locked(p);

    rt_spin_unlock(&mpart_lock, d);
}

static u32 cpart_used_locked(void)
{
    u32 i, n = 0;

    for (i = 0; i < RT_CPART_MAX; i++)
        if (cparts[i].used)
            n++;
    return n;
}

u32 rt_cpart_used(void)
{
    u64 d = rt_spin_lock(&cpart_lock);
    u32 rc = cpart_used_locked();

    rt_spin_unlock(&cpart_lock, d);
    return rc;
}

static u32 mpart_used_locked(void)
{
    u32 i, n = 0;

    for (i = 0; i < RT_MPART_MAX; i++)
        if (mparts[i].used)
            n++;
    return n;
}

u32 rt_mpart_used(void)
{
    u64 d = rt_spin_lock(&mpart_lock);
    u32 rc = mpart_used_locked();

    rt_spin_unlock(&mpart_lock, d);
    return rc;
}

void rt_mpart_show(void)
{
    u32 i;

    for (i = 0; i < RT_MPART_MAX; i++) {
        u64 d = rt_spin_lock(&mpart_lock);
        struct rt_mpart part = mparts[i];

        rt_spin_unlock(&mpart_lock, d);
        if (!part.used)
            continue;
        rt_puts("  mpart ");
        rt_puts(part.name);
        rt_puts_u64(" cur ", part.cur_pages, "/");
        rt_puts_u64("", part.max_pages, "p\n");
    }
}

static void cpart_free_locked(int id)
{
    if (id > 0 && (u32)id < RT_CPART_MAX && cparts[id].used) {
        cparts[0].budget_pct += cparts[id].budget_pct;
        cparts[id].used = 0;
        cparts[id].budget_pct = 0;
    }
}

void rt_cpart_free(int id)
{
    u64 d = rt_spin_lock(&cpart_lock);
    cpart_free_locked(id);

    rt_spin_unlock(&cpart_lock, d);
}

static void mpart_free_locked(int id)
{
    if (id >= 0 && (u32)id < RT_MPART_MAX && mparts[id].used) {
        mparts[id].used = 0;
        mparts[id].max_pages = 0;
        mparts[id].cur_pages = 0;
    }
}

void rt_mpart_free(int id)
{
    u64 d = rt_spin_lock(&mpart_lock);
    mpart_free_locked(id);

    rt_spin_unlock(&mpart_lock, d);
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

static struct rt_cpart cpart_snapshot(int id)
{
    u64 d = rt_spin_lock(&cpart_lock);
    struct rt_cpart part = cparts[id];

    rt_spin_unlock(&cpart_lock, d);
    return part;
}

void rt_aps_demo(void)
{
    int id;
    rt_task_t *ta, *tb;
    u32 a1, b1, share, ca0, a2, nth, nst;
    u32 worker_prio = rt_cur->base_prio + 1;

    if (worker_prio >= RT_NPRIO - 1) {
        rt_puts("aps: caller prio too low\n");
        return;
    }
    id = rt_cpart_alloc("demoA", 20);
    if (id < 0) {
        rt_puts("aps: cpart alloc FAIL\n");
        return;
    }
    rt_puts("aps: ph1 alloc ok\n");
    rt_sleep_ticks(RT_CPART_WIN - (rt_ticks % RT_CPART_WIN));
    rt_puts("aps: ph2 win ok\n");
    aps_a.run = 1;
    aps_a.solo = 0;
    aps_a.cnt = 0;
    aps_b.run = 1;
    aps_b.cnt = 0;
    ta = rt_task_create("apsa", aps_busy, &aps_a, worker_prio);
    tb = rt_task_create("apsb", aps_busy, &aps_b, worker_prio);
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
    nth = cpart_snapshot(id).nthrottle;
    rt_puts_u64("aps: contend a=", a1, "");
    rt_puts_u64(" b=", b1, "");
    rt_puts_u64(" share=", share, "%");
    rt_puts_u64(" A-throttled=", nth, nth ? "x ok\n" : "x FAIL\n");
    aps_a.solo = 1;
    rt_sleep_ticks(5);
    ca0 = aps_a.cnt;
    nst = cpart_snapshot(id).nsteal;
    rt_sleep_ticks(45);
    aps_a.run = 0;
    a2 = aps_a.cnt - ca0;
    nst = cpart_snapshot(id).nsteal - nst;
    rt_puts_u64("aps: solo a=", a2, " of 45");
    rt_puts_u64(" A-steals=", nst, nst ? "x ok\n" : "x FAIL\n");
    rt_cpart_show();
    rt_cpart_free(id);
}
