/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "sys_internal.h"
#include "rt_admin.h"

/* One foreground operator, one synchronous request. The submitting leader
 * stays in this syscall until reply, pinning both process and request. */
enum admin_state { IDLE, CONFIRM, QUEUED, RUNNING, DONE };
static unsigned long admin_lock;
static struct rt_admin_request request;
static struct rt_proc *sender;
static int state;
static long result;

bool rt_admin_pending(void)
{
    return __atomic_load_n(&state, __ATOMIC_ACQUIRE) == QUEUED;
}

bool rt_admin_rescue(void)
{
    return __atomic_load_n(&state, __ATOMIC_ACQUIRE) == RUNNING;
}

bool rt_admin_overflow_allowed(void)
{
    static const char name[] = "overflow";
    struct rt_proc *p = rt_cur->proc;

    if (!p || p->leader != rt_cur || !p->console_shell || p->caps != CAP_ALL ||
        !rt_admin_rescue() || request.op != RT_ADMIN_TEST)
        return false;
    for (u32 i = 0; i < sizeof(name); i++)
        if (request.name[i] != name[i])
            return false;
    return true;
}

static const char *operation(const struct rt_admin_request *r)
{
    unsigned n = 0;

    if (r->version != RT_ADMIN_VERSION)
        return NULL;
    while (n < sizeof(r->name) && r->name[n]) {
        char c = r->name[n++];

        if ((c < 'a' || c > 'z') && (c < 'A' || c > 'Z') &&
            (c < '0' || c > '9') && c != '-' && c != '_')
            return NULL;
    }
    if (n == sizeof(r->name))
        return NULL;
    switch (r->op) {
    case RT_U_HAM_ADD: return n && n < 12 && r->value ? "ham add" : NULL;
    case RT_U_HAM_BEAT: return n && n < 12 && !r->value ? "hambeat" : NULL;
    case RT_ADMIN_DEMO: return n && !r->value ? "demo" : NULL;
    case RT_ADMIN_TEST: return n && !r->value ? "test" : NULL;
    case RT_U_CRASHINFO:
        return n || r->value > 1 ? NULL : r->value ? "kdump" : "crashinfo";
    }
    if (n || r->value)
        return NULL;
    switch (r->op) {
    case RT_U_HAM_LS: return "ham ls";
    case RT_ADMIN_HOST: return "host";
    case RT_ADMIN_EXIT: return "vm-exit";
    case RT_ADMIN_RESCUE: return "rescue";
    default: return NULL;
    }
}

static void reply(long status)
{
    u64 d = rt_spin_lock(&admin_lock);

    result = status;
    __atomic_store_n(&state, DONE, __ATOMIC_RELEASE);
    rt_task_wake_all(RT_ADMIN_BIT);
    rt_spin_unlock(&admin_lock, d);
}

long sys_admin_request(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    void *buf = (void *)FR(1);
    struct rt_admin_request local;
    long rc;
    u64 d;
    int c;

    if (!p || p->leader != rt_cur)
        return -ES_EPERM;
    if (FR(0) != RT_ADMIN_SUBMIT) {
        if (!p->console_shell || p->caps != CAP_ALL)
            return -ES_EPERM;
        if (FR(0) == RT_ADMIN_REPLY && state == RUNNING) {
            reply((long)FR(1));
            return 0;
        }
        if (FR(0) != RT_ADMIN_TAKE || !rt_admin_pending())
            return -ES_EINVAL;
        if (!rt_console_foreground(sender) ||
            sys_copy_to_user_checked(buf, &request, sizeof(request))) {
            reply(-ES_EACCES);
            return -ES_EACCES;
        }
        __atomic_store_n(&state, RUNNING, __ATOMIC_RELEASE);
        return 0;
    }
    if (!rt_console_foreground(p) || p->console_root || !rt_thr_single_leader(p))
        return -ES_EPERM;
    if (sys_copy_from_user_checked(&local, buf, sizeof(local)))
        return -ES_EFAULT;
    const char *label = operation(&local);

    if (!label)
        return -ES_EINVAL;
    d = rt_spin_lock(&admin_lock);
    if (state != IDLE) {
        rt_spin_unlock(&admin_lock, d);
        return -ES_EAGAIN;
    }
    state = CONFIRM;
    rt_spin_unlock(&admin_lock, d);

    /* Read only the kernel RX queue. Redirected stdin cannot grant access. */
    rt_puts_u64("admin: pid=", p->pid, " ");
    rt_puts(label);
    rt_puts(" ");
    rt_puts(local.name);
    rt_puts_u64(" value=", local.value, "\n");
    if (rt_rx_pending()) {
        rt_puts("admin: pending input, denied\n");
        c = -1;
    } else {
        rt_puts("approve Ctrl-G, deny Ctrl-C\n");
        while ((c = rt_getc_nb()) == -1)
            rt_block_rx();
    }
    d = rt_spin_lock(&admin_lock);
    if (c != 7 || !rt_console_foreground(p)) {
        state = IDLE;
        rt_spin_unlock(&admin_lock, d);
        return -ES_EACCES;
    }
    sender = p;
    request = local;
    __atomic_store_n(&state, QUEUED, __ATOMIC_RELEASE);
    rt_spin_unlock(&admin_lock, d);
    rt_admin_wake();
    d = rt_spin_lock(&admin_lock);
    while (state != DONE) {
        rt_cur->wait_mask = RT_ADMIN_BIT;
        rt_rdy_leave(rt_cur, RT_BLOCK);
        rt_spin_unlock(&admin_lock, d);
        rt_sched();
        d = rt_spin_lock(&admin_lock);
    }
    rc = result;
    sender = NULL;
    state = IDLE;
    rt_spin_unlock(&admin_lock, d);
    rt_puts_u64("admin: result=", (u64)rc, "\n");
    return rc;
}
