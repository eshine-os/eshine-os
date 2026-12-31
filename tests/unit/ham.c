/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include "utest.h"
#define PLAT_BOARD_QEMU_VIRT 1
#include "rtos/user/ux_supervise.h"

static struct ham_policy policy;
static long arm_result, kill_result;
static unsigned kills, waits, exits;

long ux_sys4(long nr, long op, long p, long retries, long pid)
{
    CHECK(nr == ES_NR_demo && op == RT_U_HAM_ARM);
    CHECK(p == (long)&policy && retries == 0 && pid == 7);
    return arm_result;
}

long ux_sys2(long nr, long arg, long value)
{
    if (nr == ES_NR_kill) {
        CHECK(arg == 7 && value == 9 && !waits && !kills);
        kills++;
        return kill_result;
    }
    CHECK(nr == ES_NR_demo && arg == RT_U_HAM_EXIT && value == 42);
    exits++;
    return HAM_LOG;
}

long ux_sys3(long nr, long pid, long status, long options)
{
    CHECK(nr == ES_NR_wait4 && pid == 7 && options == 0);
    CHECK(kills == (unsigned)(arm_result < 0) && waits < 2);
    if (!waits++)
        return -ES_EINTR;
    *(long *)status = 42;
    return pid;
}

void ux_sleep_ticks(u32 ticks)
{
    (void)ticks;
    CHECK(0);
}

void ham_supervision(void)
{
    arm_result = -ES_EINVAL;
    CHECK(supervise(&policy, 7, 0) == arm_result);
    CHECK(kills == 1 && waits == 2 && !exits);

    /* A child that exited before kill still needs to be reaped. */
    kills = waits = 0;
    kill_result = -ES_ESRCH;
    CHECK(supervise(&policy, 7, 0) == arm_result);
    CHECK(kills == 1 && waits == 2 && !exits);

    kills = waits = 0;
    arm_result = 0;
    CHECK(supervise(&policy, 7, 0) == HAM_LOG);
    CHECK(!kills && waits == 2 && exits == 1);
}
