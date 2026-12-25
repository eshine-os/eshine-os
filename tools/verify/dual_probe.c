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

static void decimal(long value)
{
    char digits[24];
    char *p = digits + sizeof(digits);
    do {
        *--p = '0' + value % 10;
        value /= 10;
    } while (value);
    call(SYS_write, 1, (long)p, digits + sizeof(digits) - p);
}

static void measure(void)
{
    long delay[] = {0, 1000000};
    enum { SAMPLES = 200 };
    long samples[SAMPLES];
    long worst = 0;
    for (int i = 0; i < SAMPLES; i++) {
        long start = now_ns();
        if (start < 0 || call(SYS_nanosleep, (long)delay, 0, 0))
            goto error;
        long elapsed = now_ns() - start;
        if (elapsed < delay[1])
            goto error;
        samples[i] = elapsed;
        if (elapsed > worst)
            worst = elapsed;
    }
    /* Keep serial output outside the measured workload. */
    say("samples_ns");
    for (int i = 0; i < SAMPLES; i++) {
        say(" ");
        decimal(samples[i]);
    }
    say("\nmax_ns=");
    decimal(worst);
    say(" done\n");
    return;
error:
    say("measurement failed\n");
}

/* A file-empty BSS segment must start on a page boundary for ELF zeroing. */
_Alignas(65536) static volatile unsigned char ram[8 * 1024 * 1024];

void _start(void)
{
    char line[32];
    enum { IDLE, TIMER, MEMORY } mode = IDLE;
    long interval[] = {0, 100000};
    long wakes = 0;
    say("probe online\n");
    for (;;) {
        if (mode == TIMER) {
            if (call(SYS_nanosleep, (long)interval, 0, 0))
                break;
            wakes++;
        }
        if (mode == MEMORY)
            for (unsigned i = 0; i < sizeof(ram); i += 64)
                ram[i]++;
        long n = call(SYS_read, 0, (long)line, sizeof(line));
        if (mode != IDLE && n == -11) /* EAGAIN */
            continue;
        if (n <= 0)
            break;
        if (line[0] == 'm')
            measure();
        else if (line[0] == 'b' || line[0] == 't') {
            if (call(SYS_fcntl, 0, 4 /* F_SETFL */, 2048 /* O_NONBLOCK */))
                break;
            mode = line[0] == 'b' ? MEMORY : TIMER;
        } else if (mode == TIMER) {
            say("wakes=");
            decimal(wakes);
            say(" timer\n");
        } else if (mode == MEMORY) {
            say("busy\n");
        } else {
            say("idle\n");
        }
    }
    say("probe failed\n");
    for (;;)
        asm volatile("wfe");
}
