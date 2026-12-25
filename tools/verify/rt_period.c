// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 Julian Chu
/* Run under chrt. Leave the raw series in tmpfs for the serial observer. */
#include <errno.h>
#include <sched.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

int main(void)
{
	struct sched_param param;
	struct timespec next, now;
	const long period = 10000000;

	if (sched_getscheduler(0) != SCHED_FIFO ||
	    sched_getparam(0, &param) || param.sched_priority != 50 ||
	    clock_gettime(CLOCK_MONOTONIC, &next))
		return 1;
	setvbuf(stdout, NULL, _IOLBF, 0);
	printf("FIFO50 %d\n", getpid());
	for (unsigned int i = 1; ; i++) {
		int rc;
		next.tv_nsec += period;
		if (next.tv_nsec >= 1000000000) {
			next.tv_nsec -= 1000000000;
			next.tv_sec++;
		}
		do {
			rc = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME,
					     &next, NULL);
		} while (rc == EINTR);
		if (rc || clock_gettime(CLOCK_MONOTONIC, &now))
			return 1;
		long late = (now.tv_sec - next.tv_sec) * 1000000000L +
			    now.tv_nsec - next.tv_nsec;
		if (late < 0 || printf("%u %ld\n", i, late) < 0)
			return 1;
		/* Avoid a FIFO catch-up loop after host descheduling. */
		if (late >= period)
			next = now;
	}
}
