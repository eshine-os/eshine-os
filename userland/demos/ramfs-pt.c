/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include <errno.h>
#include <pthread.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <stdio.h>

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static volatile int counter;

static void *work(void *arg)
{
    pthread_mutex_lock(&mu);
    counter += (int)(long)arg;
    pthread_mutex_unlock(&mu);
    return 0;
}

static int check_nice(void)
{
    int previous = -1;

    for (int n = -20; n <= 19; n++) {
        int base = -1;

        errno = 0;
        if (setpriority(PRIO_PROCESS, 0, n) ||
            syscall(SYS_getpriority, PRIO_PROCESS, 0) != 20 - n ||
            getpriority(PRIO_PROCESS, 0) != n || errno ||
            syscall(SYS_sched_getparam, 0, &base) ||
            base < previous || (n == -20 && base != 6) ||
            (n == 0 && base != 16) || (n == 19 && base != 26)) {
            printf("nice: failed n=%d base=%d errno=%d\n", n, base, errno);
            return 1;
        }
        previous = base;
    }
    puts("nice: 40 round trips OK");
    return 0;
}

int main(void)
{
    pthread_t th[4];
    int i, bad = 0;

    for (i = 0; i < 4; i++) {
        int r = pthread_create(&th[i], 0, work, (void *)(long)(i + 1));
        if (r) {
            printf("pthread: create failed at %d errno=%d\n", i, r);
            bad = 1;
        }
    }
    if (!bad) {
        for (i = 0; i < 4; i++)
            pthread_join(th[i], 0);
        printf("pthread: 4 threads joined, counter=%d (want 10)\n",
               counter);
        printf("pthread: self=%p\n", (void *)pthread_self());
    }
    return (!bad && counter == 10) ? check_nice() : 1;
}
