/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef UX_SUPERVISE_H
#define UX_SUPERVISE_H

#include "ux_internal.h"

static long wait_service(long pid, long *status, int nohang)
{
    long rc;

    do {
        rc = ux_sys3(ES_NR_wait4, pid, (long)status, nohang);
    } while (rc == -ES_EINTR);
    return rc;
}

static long stop_service(long pid, long action)
{
    long status;
    long rc = ux_sys2(ES_NR_kill, pid, 9);

    /* The child may have exited between the policy decision and kill. */
    if (rc < 0 && rc != -ES_ESRCH)
        return rc;
    rc = wait_service(pid, &status, 0);
    if (rc != pid)
        return rc < 0 ? rc : -1;
    return action;
}

static long supervise(struct ham_policy *p, long pid, u32 retries)
{
    long status = 0;
    int timed = p->heartbeat || p->timeout;
    long action = ux_sys4(ES_NR_demo, RT_U_HAM_ARM, (long)p, retries, pid);

    if (action < 0)
        return stop_service(pid, action);
    for (;;) {
        long r = wait_service(pid, &status, timed);

        if (r == pid)
            return ux_sys2(ES_NR_demo, RT_U_HAM_EXIT, status);
        if (r < 0)
            return r;
        action = ux_sys2(ES_NR_demo, RT_U_HAM_POLL, 0);
        if (action < 0 || action == HAM_RESTART || action == HAM_TRIP)
            return stop_service(pid, action);
        ux_sleep_ticks(1);
    }
}

#endif
