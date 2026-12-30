/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include <stdio.h>
#include <time.h>

#define N_LOOPS 200
#define PERIOD_NS 10000000L
#define NB 11                        /* Bucket overruns by milliseconds. */

int main(void)
{
    struct timespec ts, t0, t1;
    long buckets[NB] = {0};
    long max_us = 0, total = 0;
    int n = 0;
    int i;

    for (i = 0; i < N_LOOPS; i++) {
        long lat_us, over_us;
        int b;

        ts.tv_sec = 0;
        ts.tv_nsec = PERIOD_NS;
        if (clock_gettime(CLOCK_MONOTONIC, &t0) || nanosleep(&ts, NULL) ||
            clock_gettime(CLOCK_MONOTONIC, &t1)) {
            perror("cyclictest: measurement failed");
            return 1;
        }
        lat_us = (t1.tv_sec - t0.tv_sec) * 1000000L +
                 (t1.tv_nsec - t0.tv_nsec) / 1000L;
        over_us = lat_us - PERIOD_NS / 1000L;
        if (over_us < 0) {
            puts("cyclictest: early wakeup");
            return 1;
        }
        if (over_us > max_us)
            max_us = over_us;
        total += over_us;
        b = (int)(over_us / 1000L);
        if (b > NB - 1)
            b = NB - 1;
        buckets[b]++;
        n++;
    }
    printf("cyclictest: %d loops period=10ms\n", n);
    for (i = 0; i < NB; i++) {
        if (i < NB - 1)
            printf("cyclictest: %d-%dms: %ld\n", i, i + 1, buckets[i]);
        else
            printf("cyclictest: >=%dms: %ld\n", NB - 1, buckets[i]);
    }
    printf("cyclictest: max=%ldus avg=%ldus\n", max_us, total / n);
    return 0;
}
