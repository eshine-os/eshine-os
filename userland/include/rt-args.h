/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#ifndef RT_ARGS_H
#define RT_ARGS_H

static inline int tool_positive(const char *s, unsigned limit, unsigned *out)
{
    unsigned value = 0;

    for (; *s; s++) {
        unsigned digit = *s - '0';

        if (digit > 9 || digit > limit || value > (limit - digit) / 10)
            return -1;
        value = value * 10 + digit;
    }
    if (!value)
        return -1;
    *out = value;
    return 0;
}

#endif
