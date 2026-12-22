/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "eshine_log.h"

LOG_MODULE_REGISTER("ham");

#define HAM_MAX 4u
#define HAM_NAME 12u

struct ham_ent {
    char name[HAM_NAME];
    u32 period;
    u32 last_beat;
    u8 state;
    u8 used;
};
static struct ham_ent ham_tab[HAM_MAX];
static unsigned long ham_lk;
static void ham_task(void *arg);
static u32 worker;

/* The governor runs one service at a time. Each arm replaces the entire
 * condition table, including deadlines and the per-attempt event latch. */
static struct {
    struct ham_policy policy;
    int pid;
    u32 started, beat, retries, fired;
} active;

long k_ham_arm(const struct ham_policy *p, u32 retries, int pid)
{
    u64 d;

    if (pid <= 0 || !p->name[0] || p->name[HAM_NAME - 1] ||
        p->limit > 255 || retries > p->limit ||
        p->heartbeat > 0x7fffffffu || p->timeout > 0x7fffffffu)
        return -ES_EINVAL;
    for (u32 i = 0; i < HAM_COUNT; i++)
        if (p->action[i] > HAM_RESTART)
            return -ES_EINVAL;
    d = rt_spin_lock(&ham_lk);
    active.policy = *p;
    active.pid = pid;
    active.started = active.beat = (u32)rt_ticks;
    active.retries = retries;
    active.fired = 0;
    rt_spin_unlock(&ham_lk, d);
    return 0;
}

long k_ham_event(int exited, long status)
{
    static const char *const events[] = { "missed", "timeout", "error", "exit" };
    static const char *const actions[] = { "none", "log", "restart", "trip" };
    u64 d = rt_spin_lock(&ham_lk);
    struct ham_policy p = active.policy;
    u32 now = (u32)rt_ticks, event, action;

    if (!active.pid)
        goto idle;
    if (exited) {
        event = status ? HAM_ERROR : HAM_EXIT;
        active.pid = 0;
    } else if (p.heartbeat && !(active.fired & (1u << HAM_MISSED)) &&
               now - active.beat >= p.heartbeat) {
        event = HAM_MISSED;
    } else if (p.timeout && !(active.fired & (1u << HAM_TIMEOUT)) &&
               now - active.started >= p.timeout) {
        event = HAM_TIMEOUT;
    } else {
        goto idle;
    }
    active.fired |= 1u << event;
    action = p.action[event];
    if (action == HAM_RESTART && active.retries >= p.limit)
        action = HAM_TRIP;
    if (action == HAM_RESTART || action == HAM_TRIP)
        active.pid = 0;
    rt_spin_unlock(&ham_lk, d);
    if (action) {
        rt_puts("ham: ");
        rt_puts(p.name);
        rt_puts(" ");
        rt_puts(events[event]);
        rt_puts(" -> ");
        rt_puts(actions[action]);
        rt_puts("\n");
        LOG_WRN("ham %s %s -> %s\n", p.name, events[event], actions[action]);
    }
    return action;

idle:
    rt_spin_unlock(&ham_lk, d);
    return HAM_NONE;
}

static const char *ham_st(u8 s)
{
    return s ? "MISSED" : "HEALTHY";
}

static struct ham_ent *ham_find(const char *name, u32 len)
{
    u32 i;

    for (i = 0; i < HAM_MAX; i++) {
        u32 j = 0;

        if (!ham_tab[i].used)
            continue;
        while (j < len && ham_tab[i].name[j] && ham_tab[i].name[j] == name[j])
            j++;
        if (j == len && ham_tab[i].name[len] == '\0')
            return &ham_tab[i];
    }
    return NULL;
}

long k_ham_add(const char *uname, u32 period)
{
    char nm[HAM_NAME];
    u32 n = 0, i;
    struct ham_ent *e;
    u64 d;

    while (uname && n < sizeof(nm) && uname[n])
        n++;
    if (!n || n == sizeof(nm) || !period || period > 0x7fffffffu)
        return -22;
    d = rt_spin_lock(&ham_lk);
    if (worker == 1) {
        rt_spin_unlock(&ham_lk, d);
        return -ES_EAGAIN;
    }
    if (!worker) {
        worker = 1;
        rt_spin_unlock(&ham_lk, d);
        rt_task_t *task = rt_task_create("hamsrv", ham_task, NULL, 9);

        d = rt_spin_lock(&ham_lk);
        worker = task ? 2 : 0;
        if (!task) {
            rt_spin_unlock(&ham_lk, d);
            return -ES_EAGAIN;
        }
    }
    rt_spin_unlock(&ham_lk, d);
    for (i = 0; i < n; i++)
        nm[i] = uname[i];
    nm[n] = '\0';
    d = rt_spin_lock(&ham_lk);
    e = ham_find(nm, n);
    if (!e) {
        for (i = 0; i < HAM_MAX; i++)
            if (!ham_tab[i].used)
                break;
        if (i == HAM_MAX) {
            rt_spin_unlock(&ham_lk, d);
            return -12;
        }
        e = &ham_tab[i];
    }
    for (i = 0; i < n; i++)
        e->name[i] = nm[i];
    e->name[n] = '\0';
    e->period = period;
    e->last_beat = (u32)rt_ticks;
    e->state = 0;
    e->used = 1;
    rt_spin_unlock(&ham_lk, d);
    return 0;
}

long k_ham_beat(const char *uname)
{
    char nm[HAM_NAME];
    u32 n = 0, i;
    struct ham_ent *e;
    u64 d;

    while (uname && n < sizeof(nm) && uname[n])
        n++;
    if (!n || n == sizeof(nm))
        return -22;
    for (i = 0; i < n; i++)
        nm[i] = uname[i];
    nm[n] = '\0';
    d = rt_spin_lock(&ham_lk);
    if (rt_cur->proc && active.pid == rt_cur->proc->pid) {
        for (i = 0; i < n && nm[i] == active.policy.name[i]; i++)
            ;
        if (i == n && !active.policy.name[i]) {
            active.beat = (u32)rt_ticks;
            active.fired &= ~(1u << HAM_MISSED);
            rt_spin_unlock(&ham_lk, d);
            return 0;
        }
    }
    if (!rt_cur->proc || !(rt_cur->proc->caps & CAP_HAM_ADMIN)) {
        rt_spin_unlock(&ham_lk, d);
        return -ES_EPERM;
    }
    e = ham_find(nm, n);
    if (!e) {
        rt_spin_unlock(&ham_lk, d);
        return -2;
    }
    e->last_beat = (u32)rt_ticks;
    bool recovered = e->state != 0;

    e->state = 0;
    rt_spin_unlock(&ham_lk, d);
    if (recovered) {
        rt_puts("ham: ");
        rt_puts(nm);
        rt_puts(" recovered\n");
        LOG_WRN("ham %s recovered\n", nm);
    }
    return 0;
}

void k_ham_ls(void)
{
    struct ham_ent snapshot[HAM_MAX];
    u64 d = rt_spin_lock(&ham_lk);
    u32 i;

    for (i = 0; i < HAM_MAX; i++)
        snapshot[i] = ham_tab[i];
    rt_spin_unlock(&ham_lk, d);
    rt_puts("ham entities:\n");
    for (i = 0; i < HAM_MAX; i++) {
        if (!snapshot[i].used)
            continue;
        rt_puts("  ");
        rt_puts(snapshot[i].name);
        rt_puts(": ");
        rt_puts(ham_st(snapshot[i].state));
        rt_puts_u64(" period=", snapshot[i].period, "\n");
    }
}

static void ham_task(void *arg)
{
    (void)arg;
    for (;;) {
        u64 d = rt_spin_lock(&ham_lk);
        u32 i;

        for (i = 0; i < HAM_MAX; i++) {
            struct ham_ent *e = &ham_tab[i];

            if (!e->used || e->state)
                continue;
            if ((u32)rt_ticks - e->last_beat > e->period * 2u) {
                struct ham_ent missed = *e;

                e->state = 1;
                rt_spin_unlock(&ham_lk, d);
                rt_puts("ham: ");
                rt_puts(missed.name);
                rt_puts(" MISSED\n");
                LOG_WRN("ham %s missed\n", missed.name);
                d = rt_spin_lock(&ham_lk);
            }
        }
        rt_spin_unlock(&ham_lk, d);
        rt_sleep_ticks(100);
    }
}
