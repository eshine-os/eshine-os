/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
/*
 * Pure C11 latency attribution and single-inflight host-queue ownership
 * helpers shared by EL2 VirtIO/vUART drivers and host unit tests.
 */
#ifndef ESHINE_VIRTIO_LATENCY_H
#define ESHINE_VIRTIO_LATENCY_H

#include <stdbool.h>
#include <stdint.h>

enum virtio_io_rc {
    VIRTIO_IO_OK = 0,
    VIRTIO_IO_BUSY = 1,
    VIRTIO_IO_TIMEOUT = 2,
    VIRTIO_IO_INVALID_COMP = 3,
    VIRTIO_IO_BAD_REQ = 4,
    VIRTIO_IO_RESET_FAIL = 5,
};

enum virtio_lat_phase {
    VIRTIO_LAT_IRQ_OFF = 0,
    VIRTIO_LAT_LOCK_HOLD = 1,
    VIRTIO_LAT_HW_WAIT = 2,
    VIRTIO_LAT_LOG_OUT = 3,
    VIRTIO_LAT_PHASE_COUNT = 4,
};

struct virtio_lat_stats {
    uint64_t calls_ok;
    uint64_t calls_busy;
    uint64_t calls_timeout;
    uint64_t calls_error;
    uint64_t max_total_ticks;
    uint64_t max_phase_ticks[VIRTIO_LAT_PHASE_COUNT];
    uint32_t first_err;
    uint32_t last_err;
    uint64_t first_err_detail;
    uint64_t timeout_ticks_last;
    uint64_t timeout_limit_ticks;
};

struct virtio_host_owner {
    uint32_t busy;
    bool failed;
};

static inline uint64_t virtio_lat_now(void)
{
#ifndef ESHINE_HOST_TEST
    uint64_t val;

    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(val));
    return val;
#else
    return 0ULL;
#endif
}

static inline void virtio_lat_reset(struct virtio_lat_stats *s)
{
    uint32_t i;

    if (!s)
        return;
    __atomic_store_n(&s->calls_ok, 0ULL, __ATOMIC_RELAXED);
    __atomic_store_n(&s->calls_busy, 0ULL, __ATOMIC_RELAXED);
    __atomic_store_n(&s->calls_timeout, 0ULL, __ATOMIC_RELAXED);
    __atomic_store_n(&s->calls_error, 0ULL, __ATOMIC_RELAXED);
    __atomic_store_n(&s->max_total_ticks, 0ULL, __ATOMIC_RELAXED);
    for (i = 0; i < VIRTIO_LAT_PHASE_COUNT; i++)
        __atomic_store_n(&s->max_phase_ticks[i], 0ULL, __ATOMIC_RELAXED);
    __atomic_store_n(&s->first_err_detail, 0ULL, __ATOMIC_RELAXED);
    __atomic_store_n(&s->last_err, (uint32_t)VIRTIO_IO_OK, __ATOMIC_RELAXED);
    __atomic_store_n(&s->timeout_ticks_last, 0ULL, __ATOMIC_RELAXED);
    __atomic_store_n(&s->timeout_limit_ticks, 0ULL, __ATOMIC_RELAXED);
    __atomic_store_n(&s->first_err, (uint32_t)VIRTIO_IO_OK, __ATOMIC_RELEASE);
}

static inline void virtio_atomic_inc_u64(uint64_t *slot)
{
#ifndef ESHINE_HOST_TEST
    uint64_t tmp;
    uint32_t fail;

    __asm__ volatile(
        "1: ldxr %0, [%2]\n"
        "   add  %0, %0, #1\n"
        "   stxr %w1, %0, [%2]\n"
        "   cbnz %w1, 1b\n"
        : "=&r"(tmp), "=&r"(fail)
        : "r"(slot)
        : "memory");
#else
    __atomic_fetch_add(slot, 1ULL, __ATOMIC_RELAXED);
#endif
}

static inline bool virtio_atomic_cas_u32_acq_rel(uint32_t *slot,
                                                 uint32_t expected,
                                                 uint32_t desired)
{
#ifndef ESHINE_HOST_TEST
    uint32_t old, fail;

    __asm__ volatile(
        "1: ldaxr %w0, [%2]\n"
        "   cmp   %w0, %w3\n"
        "   b.ne  2f\n"
        "   stlxr %w1, %w4, [%2]\n"
        "   cbnz  %w1, 1b\n"
        "   b     3f\n"
        "2: clrex\n"
        "3:\n"
        : "=&r"(old), "=&r"(fail)
        : "r"(slot), "r"(expected), "r"(desired)
        : "cc", "memory");
    return old == expected;
#else
    return __atomic_compare_exchange_n(slot, &expected, desired, false,
                                       __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
#endif
}

static inline uint32_t virtio_atomic_xchg_u32_acq(uint32_t *slot,
                                                  uint32_t desired)
{
#ifndef ESHINE_HOST_TEST
    uint32_t old, fail;

    __asm__ volatile(
        "1: ldaxr %w0, [%2]\n"
        "   stxr  %w1, %w3, [%2]\n"
        "   cbnz  %w1, 1b\n"
        : "=&r"(old), "=&r"(fail)
        : "r"(slot), "r"(desired)
        : "memory");
    return old;
#else
    return __atomic_exchange_n(slot, desired, __ATOMIC_ACQUIRE);
#endif
}

static inline void virtio_lat_update_max(uint64_t *slot, uint64_t val)
{
    if (!slot || val == 0ULL)
        return;
#ifndef ESHINE_HOST_TEST
    uint64_t cur;
    uint32_t fail;

    __asm__ volatile(
        "1: ldxr %0, [%2]\n"
        "   cmp  %3, %0\n"
        "   b.ls 2f\n"
        "   stxr %w1, %3, [%2]\n"
        "   cbnz %w1, 1b\n"
        "   b    3f\n"
        "2: clrex\n"
        "3:\n"
        : "=&r"(cur), "=&r"(fail)
        : "r"(slot), "r"(val)
        : "cc", "memory");
#else
    uint64_t cur = __atomic_load_n(slot, __ATOMIC_RELAXED);

    while (val > cur) {
        if (__atomic_compare_exchange_n(slot, &cur, val, true,
                                        __ATOMIC_RELAXED, __ATOMIC_RELAXED))
            return;
    }
#endif
}

static inline void virtio_lat_record_phase(struct virtio_lat_stats *s,
                                           enum virtio_lat_phase phase,
                                           uint64_t delta)
{
    if (!s || (uint32_t)phase >= (uint32_t)VIRTIO_LAT_PHASE_COUNT)
        return;
    virtio_lat_update_max(&s->max_phase_ticks[phase], delta);
}

static inline void virtio_lat_record_outcome(struct virtio_lat_stats *s,
                                             enum virtio_io_rc rc,
                                             uint64_t total_delta,
                                             uint64_t detail,
                                             uint64_t wait_ticks,
                                             uint64_t limit_ticks)
{
    if (!s)
        return;
    virtio_lat_update_max(&s->max_total_ticks, total_delta);
    if (rc == VIRTIO_IO_OK) {
        virtio_atomic_inc_u64(&s->calls_ok);
        return;
    }
    if (rc == VIRTIO_IO_BUSY) {
        virtio_atomic_inc_u64(&s->calls_busy);
        return;
    }
    if (rc == VIRTIO_IO_TIMEOUT) {
        virtio_atomic_inc_u64(&s->calls_timeout);
        __atomic_store_n(&s->timeout_ticks_last, wait_ticks, __ATOMIC_RELAXED);
        __atomic_store_n(&s->timeout_limit_ticks, limit_ticks, __ATOMIC_RELAXED);
    } else {
        virtio_atomic_inc_u64(&s->calls_error);
    }
    __atomic_store_n(&s->last_err, (uint32_t)rc, __ATOMIC_RELAXED);
    if (virtio_atomic_cas_u32_acq_rel(&s->first_err,
                                      (uint32_t)VIRTIO_IO_OK, (uint32_t)rc)) {
        __atomic_store_n(&s->first_err_detail, detail, __ATOMIC_RELEASE);
    }
}

static inline enum virtio_io_rc virtio_host_try_claim(struct virtio_host_owner *o)
{
    if (!o)
        return VIRTIO_IO_BAD_REQ;
    if (__atomic_load_n(&o->failed, __ATOMIC_ACQUIRE))
        return VIRTIO_IO_BAD_REQ;
    if (virtio_atomic_xchg_u32_acq(&o->busy, 1u) != 0u)
        return VIRTIO_IO_BUSY;
    if (__atomic_load_n(&o->failed, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&o->busy, 0u, __ATOMIC_RELEASE);
        return VIRTIO_IO_BAD_REQ;
    }
    return VIRTIO_IO_OK;
}

static inline void virtio_host_release(struct virtio_host_owner *o,
                                       bool latch_fail)
{
    if (!o)
        return;
    if (latch_fail)
        __atomic_store_n(&o->failed, true, __ATOMIC_RELEASE);
    __atomic_store_n(&o->busy, 0u, __ATOMIC_RELEASE);
}

static inline void virtio_host_reset_owner(struct virtio_host_owner *o)
{
    if (!o)
        return;
    __atomic_store_n(&o->failed, false, __ATOMIC_RELEASE);
    __atomic_store_n(&o->busy, 0u, __ATOMIC_RELEASE);
}

static inline enum virtio_io_rc virtio_host_check_used(uint16_t count,
                                                       uint32_t used_id,
                                                       uint32_t used_len,
                                                       uint32_t expected_len,
                                                       bool check_len)
{
    if (count == 0u)
        return VIRTIO_IO_BUSY;
    if (count != 1u || used_id != 0u)
        return VIRTIO_IO_INVALID_COMP;
    if (check_len && used_len != expected_len)
        return VIRTIO_IO_INVALID_COMP;
    return VIRTIO_IO_OK;
}

#endif /* ESHINE_VIRTIO_LATENCY_H */
