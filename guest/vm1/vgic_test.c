/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include "miniuart.h"
#include "gic.h"
#include "timer.h"
#include "hvc.h"
#include "vgic_test.h"
#include "print.h"

static volatile unsigned int vgic_test_seen[4];
static volatile unsigned int vgic_test_count;

#define VGIC_PROBE_NONE  0u
#define VGIC_PROBE_PRIO  1u
#define VGIC_PROBE_YIELD 2u
#define VGIC_PROBE_ORDER 3u

static volatile unsigned int vgic_probe_mode;
static volatile unsigned int vgic_probe_order[16];
static volatile unsigned int vgic_probe_order_n;
static volatile unsigned int vgic_probe_seen44;
static volatile unsigned int vgic_probe_seen45;
static volatile unsigned int vgic_probe_seen46;
static volatile unsigned int vgic_probe_saw45_mid;
static volatile unsigned int vgic_probe_rpr_before;
static volatile unsigned int vgic_probe_rpr_after;
static volatile unsigned int vgic_probe_rpr_nested;
static volatile unsigned int vgic_probe_rpr_post_nest;

static inline unsigned int gic_read_rpr(void)
{
    u64 v;

    __asm__ volatile("mrs %0, icc_rpr_el1" : "=r"(v));
    return (unsigned int)(v & 0xFFUL);
}

static inline void vgic_spi_pend_raw(unsigned int id)
{
    unsigned int idx = id - 32u;

    mmio_write32(VGICD_BASE + 0x204UL + 4UL * (idx >> 5),
                 1u << (idx & 31u));
}

static u64 probe_limit(u64 seconds)
{
    u64 freq = vtimer_freq();

    return seconds * (freq ? freq : 0x1000000ULL);
}

static void reset_counts(void)
{
    for (unsigned int i = 0; i < 4; i++)
        vgic_test_seen[i] = 0;
    vgic_test_count = 0;
}

void vgic_test_irq(unsigned int id)
{
    unsigned int idx = id - 32u;

    if (vgic_probe_mode == VGIC_PROBE_PRIO) {
        if (vgic_probe_order_n < 16u)
            vgic_probe_order[vgic_probe_order_n++] = id;
        if (id == 44u) {
            u64 start, spin, limit;

            vgic_probe_rpr_before = gic_read_rpr();
            vgic_spi_pend_raw(45u);
            __asm__ volatile("msr daifclr, #2; isb" ::: "memory");
            start = vtimer_now();
            spin = vtimer_freq() / 10UL;
            if (spin == 0UL)
                spin = 0x400000UL;
            while ((vtimer_now() - start) < spin)
                __asm__ volatile("nop" ::: "memory");
            vgic_probe_saw45_mid = vgic_probe_seen45;
            vgic_probe_rpr_after = gic_read_rpr();
            vgic_spi_pend_raw(46u);
            start = vtimer_now();
            limit = probe_limit(2);
            while (!vgic_probe_seen46 && (vtimer_now() - start) < limit)
                __asm__ volatile("nop" ::: "memory");
            vgic_probe_rpr_post_nest = gic_read_rpr();
            __asm__ volatile("msr daifset, #2; isb" ::: "memory");
            vgic_probe_seen44 = 1u;
        } else if (id == 46u) {
            vgic_probe_rpr_nested = gic_read_rpr();
            vgic_probe_seen46 = 1u;
        } else if (id == 45u) {
            vgic_probe_seen45 = 1u;
        }
    } else if (vgic_probe_mode == VGIC_PROBE_YIELD && id == 44u) {
        vgic_probe_rpr_before = gic_read_rpr();
        hvc_yield();
        vgic_probe_rpr_after = gic_read_rpr();
        vgic_probe_seen44 = 1u;
    } else if (vgic_probe_mode == VGIC_PROBE_ORDER) {
        if (vgic_probe_order_n < 16u)
            vgic_probe_order[vgic_probe_order_n++] = id;
        vgic_test_count++;
    } else {
        vgic_test_seen[idx >> 5] |= 1u << (idx & 31u);
        vgic_test_count++;
    }
}

static unsigned char vgicd_read8(unsigned long off)
{
    return mmio_read8(VGICD_BASE + off);
}

static void vgicd_write8(unsigned long off, unsigned char v)
{
    mmio_write8(VGICD_BASE + off, v);
}

static u64 vgicd_read64(unsigned long off)
{
    return mmio_read64(VGICD_BASE + off);
}

static void vgicd_write64(unsigned long off, u64 v)
{
    mmio_write64(VGICD_BASE + off, v);
}

static int vgic_run_spi_burst(const unsigned int *ids, unsigned int n)
{
    unsigned int want[4] = { 0, 0, 0, 0 };
    unsigned int i;
    u64 start, limit;

    reset_counts();

    for (i = 0; i < n; i++) {
        unsigned int id = ids[i];
        unsigned int idx = id - 32u;

        want[idx >> 5] |= 1u << (idx & 31u);
        vgicd_write8(0x400UL + id, 0x40u);
        vgicd_write64(0x6000UL + 8UL * id, 0ULL);
    }
    for (i = 0; i < 4; i++) {
        if (!want[i])
            continue;
        vgicd_write(0x084UL + 4UL * i,
                    vgicd_read(0x084UL + 4UL * i) | want[i]);
        vgicd_write(0x104UL + 4UL * i, want[i]);
    }

    /* Mask EL1 IRQs so all SPIs become pending simultaneously and overflow LRs. */
    __asm__ volatile("msr daifset, #2" ::: "memory");
    for (i = 0; i < 4; i++) {
        if (want[i])
            vgicd_write(0x204UL + 4UL * i, want[i]);
    }
    __asm__ volatile("msr daifclr, #2; isb" ::: "memory");

    start = vtimer_now();
    limit = probe_limit(2);
    while (vgic_test_count < n && (vtimer_now() - start) < limit)
        __asm__ volatile("nop" ::: "memory");

    for (i = 0; i < 4; i++) {
        if (want[i])
            vgicd_write(0x184UL + 4UL * i, want[i]);
    }

    if (vgic_test_count != n)
        return 0;
    for (i = 0; i < 4; i++) {
        if (vgic_test_seen[i] != want[i])
            return 0;
    }
    return 1;
}

/* Exercise multi-bank SPI distributor registers and >4 LR overflow via MI. */
void cmd_vgictest(void)
{
    static const unsigned int burst8[8] = {
        40u, 41u, 64u, 75u, 96u, 111u, 128u, 155u
    };
    static const unsigned int burst10[10] = {
        40u, 41u, 42u, 64u, 65u, 96u, 97u, 128u, 140u, 155u
    };
    int banks_ok = 1;
    unsigned int typer = vgicd_read(GICD_TYPER);
    u64 rt_val = 0x0000000100020301ULL;

    if ((typer & 0x1Fu) < 4u)
        banks_ok = 0;

    /* High SPI bank 4 (INTIDs 128..159): ISENABLER/ICENABLER + ISPENDR/ICPENDR. */
    vgicd_write(0x110UL, (1u << 12) | (1u << 27));
    if (vgicd_read(0x110UL) != ((1u << 12) | (1u << 27)))
        banks_ok = 0;
    vgicd_write(0x190UL, 1u << 12);
    if (vgicd_read(0x110UL) != (1u << 27))
        banks_ok = 0;
    vgicd_write(0x190UL, 1u << 27);
    if (vgicd_read(0x110UL) != 0u)
        banks_ok = 0;

    vgicd_write(0x210UL, 1u << 12);
    if (vgicd_read(0x210UL) != (1u << 12))
        banks_ok = 0;
    vgicd_write(0x290UL, 1u << 12);
    if (vgicd_read(0x210UL) != 0u)
        banks_ok = 0;

    /* High SPI IPRIORITYR + IROUTER readback. */
    vgicd_write8(0x400UL + 128UL, 0x40u);
    vgicd_write8(0x400UL + 155UL, 0x60u);
    if (vgicd_read8(0x400UL + 128UL) != 0x40u ||
        vgicd_read8(0x400UL + 155UL) != 0x60u)
        banks_ok = 0;

    vgicd_write64(0x6000UL + 8UL * 140UL, rt_val);
    if (vgicd_read64(0x6000UL + 8UL * 140UL) != rt_val)
        banks_ok = 0;
    vgicd_write64(0x6000UL + 8UL * 140UL, 0ULL);
    if (vgicd_read64(0x6000UL + 8UL * 140UL) != 0ULL)
        banks_ok = 0;

    /* Out-of-range offsets must be RAZ/WI without faulting EL2 or EL1. */
    vgicd_write(0x128UL, 0xFFFFFFFFu);
    vgicd_write8(0x600UL, 0xA0u);
    vgicd_write64(0x7000UL, 0x1234ULL);
    if (vgicd_read(0x128UL) != 0u ||
        vgicd_read8(0x600UL) != 0u ||
        vgicd_read64(0x7000UL) != 0ULL)
        banks_ok = 0;

    puts_uart(banks_ok ? "vgic banks OK\n" : "vgic banks FAIL\n");
    puts_uart(vgic_run_spi_burst(burst8, 8u) ?
              "vgic overflow OK\n" : "vgic overflow FAIL\n");
    puts_uart(vgic_run_spi_burst(burst10, 10u) ?
              "vgic burst10 OK\n" : "vgic burst10 FAIL\n");
}

static void vgic_spi_enable_prio(unsigned int id, unsigned char prio)
{
    unsigned int idx = id - 32u;
    unsigned int word = idx >> 5;
    unsigned int bit = 1u << (idx & 31u);

    vgicd_write8(0x400UL + id, prio);
    vgicd_write64(0x6000UL + 8UL * id, 0ULL);
    vgicd_write(0x084UL + 4UL * word, vgicd_read(0x084UL + 4UL * word) | bit);
    vgicd_write(0x104UL + 4UL * word, bit);
}

static void vgic_spi_disable_clear(unsigned int id)
{
    unsigned int idx = id - 32u;
    unsigned int word = idx >> 5;
    unsigned int bit = 1u << (idx & 31u);

    vgicd_write(0x184UL + 4UL * word, bit);
    vgicd_write(0x284UL + 4UL * word, bit);
}

void cmd_vgicprio(void)
{
    static const unsigned int ids[6] = { 50u, 51u, 52u, 53u, 54u, 55u };
    static const unsigned char prios[6] = { 0xA0u, 0x80u, 0x60u, 0x40u, 0x20u, 0x10u };
    static const unsigned int want_order[6] = { 55u, 54u, 53u, 52u, 51u, 50u };
    u64 start, limit;
    unsigned int i, rpr_idle;
    int ok1, ok2;

    vgic_probe_order_n = 0u;
    vgic_probe_seen44 = 0u;
    vgic_probe_seen45 = 0u;
    vgic_probe_seen46 = 0u;
    vgic_probe_saw45_mid = 1u;
    vgic_probe_rpr_before = 0u;
    vgic_probe_rpr_after = 0u;
    vgic_probe_rpr_nested = 0u;
    vgic_probe_rpr_post_nest = 0u;

    vgic_spi_enable_prio(44u, 0x40u);
    vgic_spi_enable_prio(45u, 0x60u);
    vgic_spi_enable_prio(46u, 0x20u);
    vgic_probe_mode = VGIC_PROBE_PRIO;
    vgic_spi_pend_raw(44u);

    start = vtimer_now();
    limit = probe_limit(3);
    while ((!vgic_probe_seen44 || !vgic_probe_seen45 || !vgic_probe_seen46) &&
           (vtimer_now() - start) < limit)
        __asm__ volatile("nop" ::: "memory");
    vgic_probe_mode = VGIC_PROBE_NONE;
    vgic_spi_disable_clear(44u);
    vgic_spi_disable_clear(45u);
    vgic_spi_disable_clear(46u);
    rpr_idle = gic_read_rpr();

    ok1 = (vgic_probe_seen44 && vgic_probe_seen45 && vgic_probe_seen46 &&
           vgic_probe_saw45_mid == 0u &&
           vgic_probe_order_n == 3u &&
           vgic_probe_order[0] == 44u &&
           vgic_probe_order[1] == 46u &&
           vgic_probe_order[2] == 45u &&
           vgic_probe_rpr_before == 0x40u &&
           vgic_probe_rpr_after == 0x40u &&
           vgic_probe_rpr_nested == 0x20u &&
           vgic_probe_rpr_post_nest == 0x40u &&
           rpr_idle == 0xFFu);
    if (ok1) {
        puts_uart("vgic prio-preempt OK\n");
    } else {
        puts_uart("vgic prio-preempt FAIL rpr=");
        put_hex64(((u64)vgic_probe_rpr_before << 32) |
                  ((u64)vgic_probe_rpr_after << 24) |
                  ((u64)vgic_probe_rpr_nested << 16) |
                  ((u64)vgic_probe_rpr_post_nest << 8) | rpr_idle);
        puts_uart(" ord=");
        put_hex64(((u64)vgic_probe_order_n << 24) |
                  ((u64)vgic_probe_order[0] << 16) |
                  ((u64)vgic_probe_order[1] << 8) |
                  vgic_probe_order[2]);
        puts_uart("\n");
    }

    vgic_probe_order_n = 0u;
    vgic_test_count = 0u;
    for (i = 0; i < 6u; i++)
        vgic_spi_enable_prio(ids[i], prios[i]);
    vgic_probe_mode = VGIC_PROBE_ORDER;
    __asm__ volatile("msr daifset, #2; isb" ::: "memory");
    for (i = 0; i < 6u; i++)
        vgic_spi_pend_raw(ids[i]);
    __asm__ volatile("msr daifclr, #2; isb" ::: "memory");

    start = vtimer_now();
    limit = probe_limit(2);
    while (vgic_test_count < 6u && (vtimer_now() - start) < limit)
        __asm__ volatile("nop" ::: "memory");
    vgic_probe_mode = VGIC_PROBE_NONE;
    for (i = 0; i < 6u; i++)
        vgic_spi_disable_clear(ids[i]);

    ok2 = (vgic_test_count == 6u && vgic_probe_order_n == 6u);
    for (i = 0; ok2 && i < 6u; i++) {
        if (vgic_probe_order[i] != want_order[i])
            ok2 = 0;
    }
    if (ok2) {
        puts_uart("vgic prio-overflow OK\n");
    } else {
        puts_uart("vgic prio-overflow FAIL ord=");
        for (i = 0; i < 6u; i++) {
            put_hex64(vgic_probe_order[i]);
            uart_putc(' ');
        }
        puts_uart("\n");
    }
}

void cmd_vgicyield(void)
{
    u64 start, limit;
    unsigned int rpr_idle;

    vgic_probe_seen44 = 0u;
    vgic_probe_rpr_before = 0u;
    vgic_probe_rpr_after = 0u;
    vgic_spi_enable_prio(44u, 0x40u);
    vgic_probe_mode = VGIC_PROBE_YIELD;
    vgic_spi_pend_raw(44u);

    start = vtimer_now();
    limit = probe_limit(2);
    while (!vgic_probe_seen44 && (vtimer_now() - start) < limit)
        __asm__ volatile("nop" ::: "memory");
    vgic_probe_mode = VGIC_PROBE_NONE;
    vgic_spi_disable_clear(44u);
    rpr_idle = gic_read_rpr();

    if (vgic_probe_seen44 &&
        vgic_probe_rpr_before == 0x40u &&
        vgic_probe_rpr_after == 0x40u &&
        rpr_idle == 0xFFu) {
        puts_uart("vgic yield-active OK\n");
    } else {
        puts_uart("vgic yield-active FAIL rpr=");
        put_hex64(((u64)vgic_probe_rpr_before << 16) |
                  ((u64)vgic_probe_rpr_after << 8) | rpr_idle);
        puts_uart("\n");
    }
}

void cmd_vgicdrop(void)
{
    unsigned int id, last_cnt = 0u;
    u64 start, quiet, limit;

    reset_counts();
    for (id = 40u; id < 112u; id++)
        vgic_spi_enable_prio(id, 0x40u);

    vgic_probe_mode = VGIC_PROBE_NONE;
    __asm__ volatile("msr daifset, #2; isb" ::: "memory");
    for (id = 40u; id < 112u; id++)
        vgic_spi_pend_raw(id);
    __asm__ volatile("msr daifclr, #2; isb" ::: "memory");

    start = vtimer_now();
    quiet = start;
    limit = probe_limit(2);
    while ((vtimer_now() - start) < limit) {
        if (vgic_test_count != last_cnt) {
            last_cnt = vgic_test_count;
            quiet = vtimer_now();
        } else if (last_cnt > 0u &&
                   (vtimer_now() - quiet) > (vtimer_freq() / 5ULL)) {
            break;
        }
        __asm__ volatile("nop" ::: "memory");
    }
    for (id = 40u; id < 112u; id++)
        vgic_spi_disable_clear(id);

    puts_uart("vgic drop-probe seen=");
    put_dec(vgic_test_count);
    puts_uart(" total=72\n");
}
