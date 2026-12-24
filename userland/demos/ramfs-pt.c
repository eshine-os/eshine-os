/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include <errno.h>
#include <pthread.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <signal.h>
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

static pthread_barrier_t fork_start;

static long fork_once(void)
{
    long pid = syscall(SYS_clone, SIGCHLD, 0, 0, 0, 0);

    if (!pid)
        syscall(SYS_exit, 0);
    return pid < 0 ? -errno : pid;
}

static void *fork_worker(void *result)
{
    pthread_barrier_wait(&fork_start);
    *(long *)result = fork_once();
    return NULL;
}

static int reap(long pid)
{
    int status = -1;

    return pid > 0 && syscall(SYS_wait4, pid, &status, 0, 0) == pid && !status;
}

static int check_fork_quota(void)
{
    pthread_t worker;
    long a, b;
    const int es_nr_rlimit_self = 583;

    if (syscall(es_nr_rlimit_self, 0, 1) ||
        pthread_barrier_init(&fork_start, NULL, 2) ||
        pthread_create(&worker, NULL, fork_worker, &b))
        return 1;
    pthread_barrier_wait(&fork_start);
    a = fork_once();
    pthread_join(worker, NULL);
    pthread_barrier_destroy(&fork_start);

    /* Keep both results outstanding: even a zombie still owns its slot. */
    int ok = (a > 0 && b == -EAGAIN) || (b > 0 && a == -EAGAIN);
    if (a > 0 && !reap(a))
        ok = 0;
    if (b > 0 && !reap(b))
        ok = 0;
    if (!ok || !reap(fork_once())) {
        printf("fork quota: failed results=%ld,%ld\n", a, b);
        return 1;
    }
    puts("fork quota: one winner, reap restores slot");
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
    return bad || counter != 10 || check_fork_quota() || check_nice();
}
