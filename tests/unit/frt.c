/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include "utest.h"
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "kernel/include/types.h"
#include "hypervisor/kernel/include/frt_acct.h"

void frt(void)
{
    struct vm_frt f = {0};

    f.budget_cycles = 200;
    f.budget_ticks = 2;
    CHECK(!frt_charge_locked(&f, 0, 100, 100, 1000, true));
    CHECK(frt_charge_locked(&f, 100, 200, 100, 1000, true));
    CHECK(frt_charge_locked(&f, 200, 950, 100, 1000, false) && f.throttled == 1);
    CHECK(!frt_charge_locked(&f, 950, 1020, 100, 1000, false));
    CHECK(f.last_used_cycles == 1000 && f.used_cycles == 20);
    CHECK(!f.throttled_frame);

    struct vm_frt dedicated = {0};
    CHECK(!frt_charge_locked(&dedicated, 0, 900, 100, 1000, true));
    CHECK(dedicated.used_cycles == 900 && !dedicated.throttled);
    CHECK(f.used_cycles == 20);
}
