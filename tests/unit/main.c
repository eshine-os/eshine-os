/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
/*
 * Host unit test driver. Note: this test binary links GPL-2.0-only kernel
 * inline helpers (stage2_range.h, frt_acct.h, rt_hrtimer_heap.h, rt_cpio.h)
 * and dual-licensed common/eshine_log_core.c.
 */
#include "utest.h"

void log_ring(void);
void log_filter(void);
void log_format(void);
void log_ratelimit(void);
void stage2(void);
void exc_policy(void);
void vgic_ctx(void);
void psci_lifecycle(void);
void resource_policy_contract(void);
void virtio_latency_contract(void);
void frt(void);
void ham_supervision(void);
void hrtimer(void);
void chacha(void);
void cpio(void);
void userland_args(void);

int main(void)
{
    unsigned passed = 0;

    RUN(log_ring);
    RUN(log_filter);
    RUN(log_format);
    RUN(log_ratelimit);
    RUN(stage2);
    RUN(exc_policy);
    RUN(vgic_ctx);
    RUN(psci_lifecycle);
    RUN(resource_policy_contract);
    RUN(virtio_latency_contract);
    RUN(frt);
    RUN(ham_supervision);
    RUN(hrtimer);
    RUN(chacha);
    RUN(cpio);
    RUN(userland_args);
    printf("PASS %u unit groups\n", passed);
    return 0;
}
