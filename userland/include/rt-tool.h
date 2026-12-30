/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#ifndef RT_TOOL_H
#define RT_TOOL_H

#include <stddef.h>
#include "rt_tool_abi.h"

static inline long tool_syscall(long nr, long a, long b, long c)
{
    register long x0 asm("x0") = a;
    register long x1 asm("x1") = b;
    register long x2 asm("x2") = c;
    register long x8 asm("x8") = nr;

    asm volatile("svc #0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x8) : "memory", "cc");
    return x0;
}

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

static inline int tool_streq(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

static inline int tool_puts(const char *s)
{
    long len = 0;

    while (s[len])
        len++;
    while (len) {
        long n = tool_syscall(ES_NR_write, 1, (long)s, len);

        if (n <= 0)
            return -1;
        s += n;
        len -= n;
    }
    return 0;
}

#endif
