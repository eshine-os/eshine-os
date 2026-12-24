/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "ux_common.h"

/* The linker places this translation unit in the EL0 image. */

int ux_streq(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

int ux_starts(const char *s, const char *pfx)
{
    while (*pfx) {
        if (*s++ != *pfx++)
            return 0;
    }
    return 1;
}

#define ES_CLOBBERS "x3", "x4", "x5", "x6", "x7", "x9", "x10", \
                    "x11", "x12", "x13", "x14", "x15", "x16",   \
                    "x17", "x18", "memory"

long ux_sys0(long nr)
{
    register long x0 __asm__("x0");
    register long x8 __asm__("x8") = nr;

    __asm__ volatile("svc #0" : "=r"(x0) : "r"(x8) : ES_CLOBBERS);
    return x0;
}

long ux_sys1(long nr, long a)
{
    register long x0 __asm__("x0") = a;
    register long x8 __asm__("x8") = nr;

    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8) : ES_CLOBBERS);
    return x0;
}

long ux_sys2(long nr, long a, long b)
{
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x8 __asm__("x8") = nr;

    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x1), "r"(x8) : ES_CLOBBERS);
    return x0;
}

long ux_sys3(long nr, long a, long b, long c)
{
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x2 __asm__("x2") = c;
    register long x3 __asm__("x3") = 0;
    register long x4 __asm__("x4") = 0;
    register long x5 __asm__("x5") = 0;
    register long x8 __asm__("x8") = nr;

    __asm__ volatile("svc #0" : "+r"(x0)
                     : "r"(x1), "r"(x2), "r"(x3), "r"(x4),
                       "r"(x5), "r"(x8)
                     : "x6", "x7", "x9", "x10", "x11", "x12",
                       "x13", "x14", "x15", "x16", "x17", "x18",
                       "memory");
    return x0;
}

long ux_sys4(long nr, long a, long b, long c, long d)
{
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x2 __asm__("x2") = c;
    register long x3 __asm__("x3") = d;
    register long x4 __asm__("x4") = 0;
    register long x5 __asm__("x5") = 0;
    register long x8 __asm__("x8") = nr;

    __asm__ volatile("svc #0" : "+r"(x0)
                     : "r"(x1), "r"(x2), "r"(x3), "r"(x4),
                       "r"(x5), "r"(x8)
                     : "x6", "x7", "x9", "x10", "x11", "x12",
                       "x13", "x14", "x15", "x16", "x17", "x18",
                       "memory");
    return x0;
}

long ux_sys6(long nr, long a, long b, long c, long d, long e, long f)
{
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x2 __asm__("x2") = c;
    register long x3 __asm__("x3") = d;
    register long x4 __asm__("x4") = e;
    register long x5 __asm__("x5") = f;
    register long x8 __asm__("x8") = nr;

    __asm__ volatile("svc #0" : "+r"(x0)
                     : "r"(x1), "r"(x2), "r"(x3), "r"(x4),
                       "r"(x5), "r"(x8)
                     : "x6", "x7", "x9", "x10", "x11", "x12",
                       "x13", "x14", "x15", "x16", "x17", "x18",
                       "memory");
    return x0;
}

void ux_puts(const char *s)
{
    unsigned long n = 0;

    while (s[n])
        n++;
    /* Console writes can complete only part of a long help message. */
    while (n) {
        long written = ux_sys3(ES_NR_write, 1, (long)s, (long)n);

        if (written <= 0)
            break;
        s += written;
        n -= written;
    }
}

void ux_put_dec(u64 v)
{
    char digits[24];
    unsigned int i = sizeof(digits) - 1;
    unsigned int n = 0, j;

    digits[i] = '\0';
    do {
        digits[--i] = (char)('0' + (v % 10));
        v /= 10;
    } while (v);
    for (j = i; digits[j] && n < sizeof(digits) - 1; j++)
        digits[n++] = digits[j];
    digits[n] = '\0';
    ux_puts(digits + i);
}

static const char hexdig[] = "0123456789abcdef";

void ux_put_hex2(u8 v)
{
    char c[2];

    c[0] = hexdig[v >> 4];
    c[1] = hexdig[v & 15];
    ux_sys3(ES_NR_write, 1, (long)c, 2);
}


int ux_split(char *args, char **argv, u32 max)
{
    int argc = 0;

    while (*args == ' ')
        args++;
    while (*args && (u32)argc < max) {
        argv[argc++] = args;
        while (*args && *args != ' ')
            args++;
        if (*args)
            *args++ = '\0';
        while (*args == ' ')
            args++;
    }
    return argc;
}


static u64 sleep_ts[2];
static const u32 sleep_gate;

void ux_sleep_ticks(u32 ticks)
{
    sleep_ts[0] = 0;
    sleep_ts[1] = (u64)ticks * 10 * 1000 * 1000;
    ux_sys4(ES_NR_futex, (long)&sleep_gate, RT_FUTEX_WAIT, 0,
         (long)sleep_ts);
}

void ux_fd_dump(const char *path, const char *tag)
{
    long fd, n, total = 0;
    char buf[64];

    fd = ux_sys1(ES_NR_fdopen, (long)path);
    if (fd < 0) {
        ux_puts("fddemo: open ");
        ux_puts(path);
        ux_puts(" failed\n");
        return;
    }
    for (;;) {
        n = ux_sys3(ES_NR_fdread, fd, (long)buf, sizeof(buf));
        if (n <= 0)
            break;
        ux_sys3(ES_NR_write, 1, (long)buf, (long)n);
        total += n;
    }
    ux_sys1(ES_NR_fdclose, fd);
    ux_puts(tag);
    ux_put_dec((u64)total);
    ux_puts(" bytes\n");
}

char rt_shell_ustack[16384] __attribute__((aligned(16)));
