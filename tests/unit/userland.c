/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include "utest.h"
#include "userland/include/rt-args.h"

void userland_args(void)
{
    unsigned out = 0;
    const char *bad[] = {"", "0", "-1", "+1", " 1", "1a", "65", "42949672961"};

    CHECK(!tool_positive("1", 64, &out) && out == 1);
    CHECK(!tool_positive("64", 64, &out) && out == 64);
    for (unsigned i = 0; i < sizeof(bad) / sizeof(*bad); i++)
        CHECK(tool_positive(bad[i], 64, &out) < 0 && out == 64);
    CHECK(!tool_positive("639", 639, &out) && out == 639);
    CHECK(tool_positive("640", 639, &out) < 0);
    CHECK(tool_positive("9", 1, &out) < 0);
}
