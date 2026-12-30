/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include "utest.h"
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "kernel/include/types.h"
#include "hypervisor/drivers/include/virtio_latency.h"

void virtio_latency_contract(void)
{
    struct virtio_lat_stats s;
    struct virtio_host_owner o;

    virtio_lat_reset(&s);
    CHECK(s.calls_ok == 0ULL && s.calls_busy == 0ULL);
    CHECK(s.calls_timeout == 0ULL && s.calls_error == 0ULL);
    CHECK(s.first_err == VIRTIO_IO_OK && s.last_err == VIRTIO_IO_OK);

    /* Phase maxima track independently and ignore smaller or invalid inputs. */
    virtio_lat_record_phase(&s, VIRTIO_LAT_IRQ_OFF, 10ULL);
    virtio_lat_record_phase(&s, VIRTIO_LAT_IRQ_OFF, 4ULL);
    virtio_lat_record_phase(&s, VIRTIO_LAT_LOCK_HOLD, 25ULL);
    virtio_lat_record_phase(&s, VIRTIO_LAT_HW_WAIT, 500ULL);
    virtio_lat_record_phase(&s, VIRTIO_LAT_LOG_OUT, 120ULL);
    virtio_lat_record_phase(&s, VIRTIO_LAT_PHASE_COUNT, 999ULL);
    CHECK(s.max_phase_ticks[VIRTIO_LAT_IRQ_OFF] == 10ULL);
    CHECK(s.max_phase_ticks[VIRTIO_LAT_LOCK_HOLD] == 25ULL);
    CHECK(s.max_phase_ticks[VIRTIO_LAT_HW_WAIT] == 500ULL);
    CHECK(s.max_phase_ticks[VIRTIO_LAT_LOG_OUT] == 120ULL);

    /* OK and BUSY must not latch first_err. */
    virtio_lat_record_outcome(&s, VIRTIO_IO_OK, 30ULL, 0x1ULL, 0ULL, 0ULL);
    virtio_lat_record_outcome(&s, VIRTIO_IO_BUSY, 12ULL, 0x2ULL, 0ULL, 0ULL);
    CHECK(s.calls_ok == 1ULL && s.calls_busy == 1ULL);
    CHECK(s.max_total_ticks == 30ULL);
    CHECK(s.first_err == VIRTIO_IO_OK && s.last_err == VIRTIO_IO_OK);

    /* First real error latches permanently; later timeout updates last_err only. */
    virtio_lat_record_outcome(&s, VIRTIO_IO_INVALID_COMP, 80ULL, 0x42ULL, 0ULL, 0ULL);
    virtio_lat_record_outcome(&s, VIRTIO_IO_TIMEOUT, 1005ULL, 0x99ULL, 1000ULL, 900ULL);
    CHECK(s.calls_error == 1ULL && s.calls_timeout == 1ULL);
    CHECK(s.max_total_ticks == 1005ULL);
    CHECK(s.first_err == VIRTIO_IO_INVALID_COMP);
    CHECK(s.first_err_detail == 0x42ULL);
    CHECK(s.last_err == VIRTIO_IO_TIMEOUT);
    CHECK(s.timeout_ticks_last == 1000ULL);
    CHECK(s.timeout_limit_ticks == 900ULL);

    virtio_lat_reset(&s);
    CHECK(s.max_total_ticks == 0ULL && s.first_err == VIRTIO_IO_OK);
    CHECK(s.calls_error == 0ULL && s.calls_timeout == 0ULL);

    /* Single-inflight host-queue owner state machine. */
    virtio_host_reset_owner(&o);
    CHECK(virtio_host_try_claim(&o) == VIRTIO_IO_OK);
    CHECK(virtio_host_try_claim(&o) == VIRTIO_IO_BUSY);
    virtio_host_release(&o, false);
    CHECK(virtio_host_try_claim(&o) == VIRTIO_IO_OK);
    virtio_host_release(&o, true);
    CHECK(virtio_host_try_claim(&o) == VIRTIO_IO_BAD_REQ);
    virtio_host_reset_owner(&o);
    CHECK(virtio_host_try_claim(&o) == VIRTIO_IO_OK);
    virtio_host_release(&o, false);

    /* Used-ring completion validation. */
    CHECK(virtio_host_check_used(0u, 0u, 0u, 513u, true) == VIRTIO_IO_BUSY);
    CHECK(virtio_host_check_used(1u, 0u, 513u, 513u, true) == VIRTIO_IO_OK);
    CHECK(virtio_host_check_used(2u, 0u, 513u, 513u, true) == VIRTIO_IO_INVALID_COMP);
    CHECK(virtio_host_check_used(1u, 1u, 513u, 513u, true) == VIRTIO_IO_INVALID_COMP);
    CHECK(virtio_host_check_used(1u, 0u, 512u, 513u, true) == VIRTIO_IO_INVALID_COMP);
    CHECK(virtio_host_check_used(1u, 0u, 12u, 513u, false) == VIRTIO_IO_OK);
}
