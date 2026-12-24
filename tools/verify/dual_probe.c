// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 Julian Chu
/* Freestanding AArch64 Linux /init for the dual Linux QEMU experiment. */
enum { SYS_read = 63, SYS_write = 64, SYS_fcntl = 25,
       SYS_nanosleep = 101, SYS_clock_gettime = 113 };

static long call(long nr, long a, long b, long c)
{
    register long x8 asm("x8") = nr;
    register long x0 asm("x0") = a;
    register long x1 asm("x1") = b;
    register long x2 asm("x2") = c;
    asm volatile("svc 0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2) : "memory");
    return x0;
}

#define say(msg) call(SYS_write, 1, (long)(msg), sizeof(msg) - 1)

static long now_ns(void)
{
    long ts[2];
    if (call(SYS_clock_gettime, 1 /* CLOCK_MONOTONIC */, (long)ts, 0))
        return -1;
    return ts[0] * 1000000000L + ts[1];
}

static void measure(void)
{
    long delay[] = {0, 1000000};
    long worst = 0;
    for (int i = 0; i < 200; i++) {
        long start = now_ns();
        if (start < 0 || call(SYS_nanosleep, (long)delay, 0, 0))
            goto error;
        long elapsed = now_ns() - start;
        if (elapsed < delay[1])
            goto error;
        if (elapsed > worst)
            worst = elapsed;
    }
    char digits[24];
    char *p = digits + sizeof(digits);
    do {
        *--p = '0' + worst % 10;
        worst /= 10;
    } while (worst);
    say("max_ns=");
    call(SYS_write, 1, (long)p, digits + sizeof(digits) - p);
    say(" done\n");
    return;
error:
    say("measurement failed\n");
}

static volatile unsigned char ram[8 * 1024 * 1024];

void _start(void)
{
    char line[32];
    int busy = 0;
    say("probe online\n");
    for (;;) {
        if (busy)
            for (unsigned i = 0; i < sizeof(ram); i += 64)
                ram[i]++;
        long n = call(SYS_read, 0, (long)line, sizeof(line));
        if (busy && n == -11) /* EAGAIN */
            continue;
        if (n <= 0)
            break;
        if (line[0] == 'm')
            measure();
        else if (line[0] == 'b') {
            if (call(SYS_fcntl, 0, 4 /* F_SETFL */, 2048 /* O_NONBLOCK */))
                break;
            busy = 1;
        } else if (busy) {
            say("busy\n");
        } else {
            say("idle\n");
        }
    }
    say("probe failed\n");
    for (;;)
        asm volatile("wfe");
}
