/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"

static u64 fp_sum_check(u64 n, u64 want)
{
    u64 got;

    __asm__ volatile(
        "fmov  d0, xzr\n\t"
        "mov   x9, #1\n\t"
        "1:\n\t"
        "scvtf d1, x9\n\t"
        "fadd  d0, d0, d1\n\t"
        "add   x9, x9, #1\n\t"
        "cmp   x9, %1\n\t"
        "b.lt  1b\n\t"
        "fcvtzu %0, d0\n\t"
        : "=r"(got)
        : "r"(n + 1)
        : "v0", "v1", "x9", "cc");
    return got == want;
}

void rt_fp_task(void *arg)
{
    (void)arg;
    if (fp_sum_check(1000000ULL, 500000500000ULL))
        rt_puts("fp OK: 500000500000\n");
    else
        rt_puts("fp FAIL: fp state corrupted\n");
}

/* Each CPU tracks the task whose FP state is live in its registers. */
rt_task_t *rt_fp_owner_arr[RT_NCPU];
u32 rt_fp_stat_arr[RT_NCPU];
u32 rt_fp_saves;
static unsigned long fp_lk;

u32 rt_fp_stat_total(void)
{
    return rt_fp_stat_arr[0] + rt_fp_stat_arr[1];
}

static void fp_frame_save(rt_task_t *t)
{
    __asm__ volatile(
        "stp q0,  q1,  [%0, #(96+0)]\n\t"
        "stp q2,  q3,  [%0, #(96+32)]\n\t"
        "stp q4,  q5,  [%0, #(96+64)]\n\t"
        "stp q6,  q7,  [%0, #(96+96)]\n\t"
        "stp q8,  q9,  [%0, #(96+128)]\n\t"
        "stp q10, q11, [%0, #(96+160)]\n\t"
        "stp q12, q13, [%0, #(96+192)]\n\t"
        "stp q14, q15, [%0, #(96+224)]\n\t"
        "stp q16, q17, [%0, #(96+256)]\n\t"
        "stp q18, q19, [%0, #(96+288)]\n\t"
        "stp q20, q21, [%0, #(96+320)]\n\t"
        "stp q22, q23, [%0, #(96+352)]\n\t"
        "stp q24, q25, [%0, #(96+384)]\n\t"
        "stp q26, q27, [%0, #(96+416)]\n\t"
        "stp q28, q29, [%0, #(96+448)]\n\t"
        "stp q30, q31, [%0, #(96+480)]\n\t"
        "mrs x9, fpcr\n\t"
        "mrs x10, fpsr\n\t"
        "str x9, [%0, #608]\n\t"
        "str x10, [%0, #616]"
        :: "r"(t) : "x9", "x10", "memory");
}

static void fp_frame_load(rt_task_t *t)
{
    __asm__ volatile(
        "ldp q0,  q1,  [%0, #(96+0)]\n\t"
        "ldp q2,  q3,  [%0, #(96+32)]\n\t"
        "ldp q4,  q5,  [%0, #(96+64)]\n\t"
        "ldp q6,  q7,  [%0, #(96+96)]\n\t"
        "ldp q8,  q9,  [%0, #(96+128)]\n\t"
        "ldp q10, q11, [%0, #(96+160)]\n\t"
        "ldp q12, q13, [%0, #(96+192)]\n\t"
        "ldp q14, q15, [%0, #(96+224)]\n\t"
        "ldp q16, q17, [%0, #(96+256)]\n\t"
        "ldp q18, q19, [%0, #(96+288)]\n\t"
        "ldp q20, q21, [%0, #(96+320)]\n\t"
        "ldp q22, q23, [%0, #(96+352)]\n\t"
        "ldp q24, q25, [%0, #(96+384)]\n\t"
        "ldp q26, q27, [%0, #(96+416)]\n\t"
        "ldp q28, q29, [%0, #(96+448)]\n\t"
        "ldp q30, q31, [%0, #(96+480)]\n\t"
        "ldr x9, [%0, #608]\n\t"
        "ldr x10, [%0, #616]\n\t"
        "msr fpcr, x9\n\t"
        "msr fpsr, x10"
        :: "r"(t) : "x9", "x10", "memory");
}

/* EL0 and EL1 share the first-use trap handler. */
void rt_fp_trap_cur(void)
{
    u32 me = rt_cpu_id();
    rt_task_t *cur = rt_cur;
    rt_task_t *old;
    u64 d;

    __asm__ volatile(
        "mrs x9, cpacr_el1\n\t"
        "orr x9, x9, #0x300000\n\t"
        "msr cpacr_el1, x9\n\t"
        "isb"
        ::: "x9", "memory");
    d = rt_spin_lock(&fp_lk);
    old = rt_fp_owner_arr[me];
    if (old && old != cur) {
        fp_frame_save(old);
        rt_fp_saves++;
    }
    if (old != cur) {
        fp_frame_load(cur);
        rt_fp_owner_arr[me] = cur;
    }
    rt_spin_unlock(&fp_lk, d);
}

/* Called on the outgoing CPU with IRQs masked. */
void rt_fp_release_cpu(rt_task_t *t)
{
    u64 d = rt_spin_lock(&fp_lk);

    if (rt_fp_owner == t) {
        __asm__ volatile("mrs x9, cpacr_el1\n\t"
                         "orr x9, x9, #0x300000\n\t"
                         "msr cpacr_el1, x9\n\tisb" ::: "x9", "memory");
        fp_frame_save(t);
        rt_fp_owner = NULL;
    }
    rt_spin_unlock(&fp_lk, d);
}

void rt_fp_drop_task(rt_task_t *t)
{
    u64 d = rt_spin_lock(&fp_lk);
    u32 c;

    for (c = 0; c < RT_NCPU; c++)
        if (rt_fp_owner_arr[c] == t)
            rt_fp_owner_arr[c] = NULL;
    rt_spin_unlock(&fp_lk, d);
}

void rt_fp_fork_copy(rt_task_t *dst, rt_task_t *src)
{
    u32 me = rt_cpu_id();
    u64 d = rt_spin_lock(&fp_lk);
    u32 i;

    if (rt_fp_owner_arr[me] == src) {
        __asm__ volatile(
            "mrs x9, cpacr_el1\n\t"
            "orr x9, x9, #0x300000\n\t"
            "msr cpacr_el1, x9\n\t"
            "isb"
            ::: "x9", "memory");
        fp_frame_save(src);
    }
    for (i = 0; i < 64; i++)
        dst->q[i] = src->q[i];
    dst->fpcr = src->fpcr;
    dst->fpsr = src->fpsr;
    rt_spin_unlock(&fp_lk, d);
}

struct rt_exception_entry {
    u64 fault;
    u64 fixup;
};

extern const struct rt_exception_entry __ex_table_start[], __ex_table_end[];

void rt_sync_fault(void)
{
    u64 esr;

    __asm__ volatile("mrs %0, esr_el1" : "=r"(esr));
    if ((esr >> 26) == 0x07) {
        rt_fp_trap_cur();
        return;
    }
    if ((esr >> 26) == 0x25) {
        const struct rt_exception_entry *entry;
        u64 elr;

        __asm__ volatile("mrs %0, elr_el1" : "=r"(elr));
        for (entry = __ex_table_start; entry < __ex_table_end; entry++) {
            if (entry->fault == elr) {
                __asm__ volatile("msr elr_el1, %0" :: "r"(entry->fixup));
                return;
            }
        }
    }
    rt_panic_fault("unhandled sync exception");
}

static void fpdual_range_sum(u64 lo, u64 hi, u64 *acc)
{
    u64 tmp;

    __asm__ volatile(
        "fmov  d0, xzr\n\t"
        "mov   x9, %1\n\t"
        "1:\n\t"
        "scvtf d1, x9\n\t"
        "fadd  d0, d0, d1\n\t"
        "add   x9, x9, #1\n\t"
        "cmp   x9, %2\n\t"
        "b.le  1b\n\t"
        "fcvtzu %0, d0\n\t"
        : "=r"(tmp)
        : "r"(lo), "r"(hi)
        : "v0", "v1", "x9", "cc");
    *acc += tmp;
}

static void fpdual_range_half(u64 lo, u64 hi, u64 *acc)
{
    u64 tmp;

    __asm__ volatile(
        "fmov  d0, xzr\n\t"
        "fmov  d2, #0.5\n\t"
        "mov   x9, %1\n\t"
        "1:\n\t"
        "scvtf d1, x9\n\t"
        "fmul  d1, d1, d2\n\t"
        "fadd  d0, d0, d1\n\t"
        "add   x9, x9, #1\n\t"
        "cmp   x9, %2\n\t"
        "b.le  1b\n\t"
        "fcvtzu %0, d0\n\t"
        : "=r"(tmp)
        : "r"(lo), "r"(hi)
        : "v0", "v1", "v2", "x9", "cc");
    *acc += tmp;
}

void rt_fp_smp_a_task(void *arg)
{
    u64 got = 0;

    (void)arg;
    fpdual_range_sum(1ULL, 1000000ULL, &got);
    if (got == 500000500000ULL)
        rt_puts("fpsmp: cpu0 A OK: 500000500000\n");
    else
        rt_puts_u64("fpsmp: cpu0 A FAIL: ", got, "\n");
}

void rt_fp_smp_b_task(void *arg)
{
    u64 got = 0;

    (void)arg;
    fpdual_range_half(1ULL, 1000000ULL, &got);
    if (got == 250000250000ULL)
        rt_puts("fpsmp: cpu1 B OK: 250000250000\n");
    else
        rt_puts_u64("fpsmp: cpu1 B FAIL: ", got, "\n");
}

void rt_fp_dual_a_task(void *arg)
{
    u64 got = 0;

    (void)arg;
    fpdual_range_sum(1ULL, 700000ULL, &got);
    rt_sleep_ticks(1);
    fpdual_range_sum(700001ULL, 1000000ULL, &got);
    if (got == 500000500000ULL)
        rt_puts("fpdual: A OK: 500000500000\n");
    else
        rt_puts_u64("fpdual: A FAIL: ", got, "\n");
}

void rt_fp_dual_task(void *arg)
{
    u64 got = 0;

    (void)arg;
    fpdual_range_half(1ULL, 700000ULL, &got);
    rt_sleep_ticks(1);
    fpdual_range_half(700001ULL, 1000000ULL, &got);
    if (got == 250000250000ULL)
        rt_puts("fpdual: B OK: 250000250000\n");
    else
        rt_puts_u64("fpdual: B FAIL: ", got, "\n");
}
