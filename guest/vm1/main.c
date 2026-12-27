/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include "miniuart.h"
#include "virtio.h"
#include "gic.h"
#include "hvc.h"
#include "timer.h"
#include "fdt.h"
#include "xvm.h"

#ifndef GUEST_ID
#define GUEST_ID 0
#endif

#if GUEST_ID == 0
#define BANNER "eshine-guest VM0 @EL1 via stage-2 (vuart @trap)\n"
#define PROMPT "vm0> "
#elif GUEST_ID == 1
#define BANNER "eshine-guest VM1 @EL1 via stage-2 (vuart @trap)\n"
#define PROMPT "vm1> "
#else
#error "GUEST_ID must be 0 or 1"
#endif

#define GBUF_MAX 128

static char linebuf[GBUF_MAX];
static volatile unsigned int wake_count;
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

/* Disable the timer before EOI so the level interrupt cannot retrigger. */
void guest_irq_c(void)
{
    u64 iar = gic_claim();

    if (iar == GUEST_INTID_VTIMER) {
        vtimer_disable();
        wake_count++;
    } else if (iar == GUEST_INTID_UART) {
        uart_rx_isr();
    } else if (iar == GUEST_INTID_VIRTIO) {
        virtio_isr();
    } else if (iar >= 32UL && iar < 160UL) {
        unsigned int id = (unsigned int)iar;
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
                limit = 2ULL * vtimer_freq();
                if (limit == 0ULL)
                    limit = 0x2000000ULL;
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
    if (iar != GUEST_INTID_SPURIOUS)
        gic_eoir(iar);
}

static int streq(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

static int starts(const char *s, const char *pfx)
{
    while (*pfx) {
        if (*s++ != *pfx++)
            return 0;
    }
    return 1;
}

/* The instruction immediately after SMC must execute exactly once. */
static int smc_check(u64 fid, int nonzero_imm, u64 expected)
{
    register u64 result __asm__("x0") = fid;
    u64 steps = 0;

    if (nonzero_imm)
        __asm__ volatile("smc #1\n\tadd %1, %1, #1"
                         : "+r"(result), "+r"(steps) :: "memory");
    else
        __asm__ volatile("smc #0\n\tadd %1, %1, #1"
                         : "+r"(result), "+r"(steps) :: "memory");
    return result == expected && steps == 1;
}

/* Exercise virtualized CNTP_*_EL0 registers and verify CNTV isolation. */
static void cmd_cntptest(void)
{
    u64 ctl0, ctl1, ctl2, cval, tval, future;
    u64 cntv_cval_a, cntv_ctl_a, cntv_cval_b, cntv_ctl_b, want_cntv_cval;
    int ctl_ok, cval_ok, tval_ok, iso_ok;

    __asm__ volatile("mrs %0, cntp_ctl_el0" : "=r"(ctl0));
    __asm__ volatile("msr cntp_cval_el0, %0" :: "r"(~0ULL));
    __asm__ volatile("msr cntp_ctl_el0, %0" :: "r"(0xFFFFFFFFULL));
    __asm__ volatile("mrs %0, cntp_ctl_el0" : "=r"(ctl1));
    __asm__ volatile("msr cntp_ctl_el0, xzr");
    __asm__ volatile("mrs %0, cntp_ctl_el0" : "=r"(ctl2));
    ctl_ok = (ctl0 == 0ULL && ctl1 == 3ULL && ctl2 == 0ULL);
    puts_uart(ctl_ok ? "cntp ctl OK\n" : "cntp ctl FAIL\n");

    __asm__ volatile("msr cntp_cval_el0, %0" :: "r"(0x123456789abcdef0ULL));
    __asm__ volatile("mrs %0, cntp_cval_el0" : "=r"(cval));
    cval_ok = (cval == 0x123456789abcdef0ULL);
    puts_uart(cval_ok ? "cntp cval OK\n" : "cntp cval FAIL\n");

    __asm__ volatile("msr cntp_ctl_el0, %0" :: "r"(3ULL));
    __asm__ volatile("msr cntp_tval_el0, %0" :: "r"((u64)(unsigned int)(-100)));
    __asm__ volatile("mrs %0, cntp_ctl_el0" : "=r"(ctl1));
    __asm__ volatile("mrs %0, cntp_tval_el0" : "=r"(tval));
    tval_ok = (ctl1 == 7ULL && (tval >> 32) == 0ULL &&
               (int)(unsigned int)tval <= -100);

    future = 5ULL * vtimer_freq();
    if (future == 0ULL || future > 0x3FFFFFFFULL)
        future = 0x10000000ULL;
    __asm__ volatile("msr cntp_tval_el0, %0" :: "r"(future));
    __asm__ volatile("mrs %0, cntp_ctl_el0" : "=r"(ctl2));
    __asm__ volatile("mrs %0, cntp_tval_el0" : "=r"(tval));
    tval_ok = tval_ok && (ctl2 == 3ULL && (tval >> 32) == 0ULL &&
                          tval > 0ULL && tval <= future);

    __asm__ volatile("msr cntp_tval_el0, %0" :: "r"((u64)(unsigned int)(-1)));
    __asm__ volatile("msr cntp_ctl_el0, %0" :: "r"(1ULL));
    __asm__ volatile("mrs %0, cntp_ctl_el0" : "=r"(ctl1));
    tval_ok = tval_ok && (ctl1 == 5ULL);
    puts_uart(tval_ok ? "cntp tval OK\n" : "cntp tval FAIL\n");

    want_cntv_cval = vtimer_now() + 10ULL * vtimer_freq();
    __asm__ volatile("msr cntv_cval_el0, %0" :: "r"(want_cntv_cval));
    __asm__ volatile("msr cntv_ctl_el0, %0" :: "r"(3ULL));
    __asm__ volatile("mrs %0, cntv_cval_el0" : "=r"(cntv_cval_a));
    __asm__ volatile("mrs %0, cntv_ctl_el0" : "=r"(cntv_ctl_a));

    __asm__ volatile("msr cntp_cval_el0, %0" :: "r"(0x00abcdef12345678ULL));
    __asm__ volatile("msr cntp_ctl_el0, %0" :: "r"(3ULL));
    __asm__ volatile("mrs %0, cntv_cval_el0" : "=r"(cntv_cval_b));
    __asm__ volatile("mrs %0, cntv_ctl_el0" : "=r"(cntv_ctl_b));

    vtimer_disable();
    wake_count = 0;
    vtimer_arm_seconds(1);
    while (!wake_count)
        __asm__ volatile("wfi" ::: "memory");
    wake_count = 0;

    iso_ok = (cntv_cval_a == want_cntv_cval && cntv_cval_b == want_cntv_cval &&
              (cntv_ctl_a & 3ULL) == 3ULL && (cntv_ctl_b & 3ULL) == 3ULL);
    puts_uart(iso_ok ? "cntp cntv-iso OK\n" : "cntp cntv-iso FAIL\n");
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

    for (i = 0; i < 4; i++)
        vgic_test_seen[i] = 0;
    vgic_test_count = 0;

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
    limit = 2ULL * vtimer_freq();
    if (limit == 0ULL)
        limit = 0x2000000ULL;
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
static void cmd_vgictest(void)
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

static void put_hex64(u64 v)
{
    char hex[17];
    int i;

    for (i = 15; i >= 0; i--) {
        hex[i] = "0123456789abcdef"[v & 0xFUL];
        v >>= 4;
    }
    hex[16] = '\0';
    puts_uart(hex);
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

static void cmd_vgicprio(void)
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
    limit = 3ULL * vtimer_freq();
    if (limit == 0ULL)
        limit = 0x3000000ULL;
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
    limit = 2ULL * vtimer_freq();
    if (limit == 0ULL)
        limit = 0x2000000ULL;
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

static void cmd_vgicyield(void)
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
    limit = 2ULL * vtimer_freq();
    if (limit == 0ULL)
        limit = 0x2000000ULL;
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

static void put_dec(unsigned int v)
{
    char buf[12];
    int i = 0;

    if (v == 0u) {
        uart_putc('0');
        return;
    }
    while (v > 0u && i < 11) {
        buf[i++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (i > 0)
        uart_putc(buf[--i]);
}

static void cmd_vgicdrop(void)
{
    unsigned int id, last_cnt = 0u;
    u64 start, quiet, limit;

    for (id = 0; id < 4u; id++)
        vgic_test_seen[id] = 0u;
    vgic_test_count = 0u;
    for (id = 40u; id < 112u; id++)
        vgic_spi_enable_prio(id, 0x40u);

    vgic_probe_mode = VGIC_PROBE_NONE;
    __asm__ volatile("msr daifset, #2; isb" ::: "memory");
    for (id = 40u; id < 112u; id++)
        vgic_spi_pend_raw(id);
    __asm__ volatile("msr daifclr, #2; isb" ::: "memory");

    start = vtimer_now();
    quiet = start;
    limit = 2ULL * vtimer_freq();
    if (limit == 0ULL)
        limit = 0x2000000ULL;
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

static void cmd_exit(void)
{
    hvc_exit();
}

static void cmd_yield(void)
{
    puts_uart("yielding...\n");
    hvc_yield();
    puts_uart("resumed\n");
}

static void cmd_smctest(void)
{
    puts_uart(smc_check(0x84000000UL, 0, 0x10001UL) ?
              "smc version OK\n" : "smc version FAIL\n");
    puts_uart(smc_check(0xc2000000UL, 0, ~0UL) ?
              "smc sip OK\n" : "smc sip FAIL\n");
    puts_uart(smc_check(0xc3000000UL, 0, ~0UL) ?
              "smc oem OK\n" : "smc oem FAIL\n");
    puts_uart(smc_check(0x8000ffffUL, 0, ~0UL) ?
              "smc unknown OK\n" : "smc unknown FAIL\n");
    puts_uart(smc_check(0x84000000UL, 1, ~0UL) ?
              "smc imm OK\n" : "smc imm FAIL\n");
}

static void cmd_selftest(void)
{
    u64 sum = 0;
    unsigned int i;

    for (i = 0; i < 100; i++) {
        sum += i;
        __asm__ volatile("" : "+r"(sum));
        uart_putc('.');
    }
    if (sum == 4950)
        puts_uart("\nselftest OK\n");
    else
        puts_uart("\nselftest FAIL\n");
}

static void cmd_host(void)
{
    puts_uart("releasing console...\n");
    hvc_host();
}

static void cmd_xvm(void)
{
    struct xvm_win *w = (struct xvm_win *)PLAT_XVM_SHM_IPA;

    puts_uart("xvm: waiting for vm0...\n");
    while (w->ack == w->seq)
        __asm__ volatile("" ::: "memory");
    __asm__ volatile("dmb ishld" ::: "memory");
    puts_uart("xvm: got '");
    puts_uart(w->text);
    puts_uart("' seq=0x");
    put_hex64(w->seq);
    uart_putc('\n');
    w->ack = w->seq;
    puts_uart("xvm: acked\n");
}

static void cmd_spin(void)
{
    u64 cnt = 3000000000ULL;

    puts_uart("spinning...\n");
    while (cnt > 0) {
        cnt--;
        __asm__ volatile("" ::: "memory");
    }
    puts_uart("spun 3G iters (preempted ok)\n");
}

static void cmd_dwrite(void)
{
    char *p = g_data;
    const char *msg = "ESHINE-BLK-persist";

    while (*msg)
        *p++ = *msg++;
    virtio_blk_do(1);
    puts_uart("blk wrote\n");
}

static void cmd_dread(void)
{
    g_data[0] = 0;
    virtio_blk_do(0);
    puts_uart("blk read: ");
    puts_uart(g_data);
    puts_uart("\n");
}

extern void guest_a32_sync_gadget(void);
extern void guest_a32_irq_gadget(void);

static void enter_a32_probe(const char *label, void (*gadget)(void), u64 arg0)
{
    u64 pfr0;
    register u64 r_arg0 __asm__("x0") = arg0;

    __asm__ volatile("mrs %0, id_aa64pfr0_el1" : "=r"(pfr0));
    if ((pfr0 & 0xFUL) != 2UL) {
        puts_uart("a32 unsupported by cpu\n");
        return;
    }
    puts_uart(label);
    __asm__ volatile(
        "msr elr_el1, %0\n\t"
        "msr spsr_el1, %1\n\t"
        "isb\n\t"
        "eret"
        :: "r"((u64)gadget), "r"(0x10UL), "r"(r_arg0)
        : "memory");
    puts_uart("unreachable\n");
}

static void cmd_a32sync(void)
{
    enter_a32_probe("entering a32 sync probe...\n",
                    guest_a32_sync_gadget, 0x30000000UL);
}

static void cmd_a32irq(void)
{
    enter_a32_probe("entering a32 irq probe...\n",
                    guest_a32_irq_gadget, 0UL);
}

static void cmd_fault(void)
{
    puts_uart("triggering unmapped read...\n");
    (void)*(volatile u64 *)0x30000000UL;
    puts_uart("unreachable\n");
}

static void cmd_help(void)
{
    puts_uart("Commands: echo <text>  sleep [1-9]  selftest  yield  host  exit\n"
              "Tests: smctest  cntptest  vgictest  xvm  spin  dwrite  dread  fault\n"
              "Console: Ctrl-^ (Ctrl-Shift-6), then 0/1/2 switches to a running VM.\n"
              "         Ctrl-] or Ctrl-^ then h returns to the hypervisor.\n");
}

static const struct {
    const char *name;
    void (*fn)(void);
} guest_cmds[] = {
    { "help",     cmd_help },
    { "exit",     cmd_exit },
    { "yield",    cmd_yield },
    { "smctest",  cmd_smctest },
    { "cntptest", cmd_cntptest },
    { "vgictest", cmd_vgictest },
    { "vgicprio", cmd_vgicprio },
    { "vgicyield", cmd_vgicyield },
    { "vgicdrop", cmd_vgicdrop },
    { "selftest", cmd_selftest },
    { "host",     cmd_host },
    { "xvm",      cmd_xvm },
    { "spin",     cmd_spin },
    { "dwrite",   cmd_dwrite },
    { "dread",    cmd_dread },
    { "fault",    cmd_fault },
    { "a32sync",  cmd_a32sync },
    { "a32irq",   cmd_a32irq },
};

void guest_main(void)
{
    unsigned int idx = 0;

    uart_pl011_init();
    gic_dist_init();
    gic_guest_enable();
    virtio_blk_init();
    {
        unsigned long md = 0, want = 0x5678UL;

        __asm__ volatile("msr mdscr_el1, %0" :: "r"(want));
        __asm__ volatile("mrs %0, mdscr_el1" : "=r"(md));
        puts_uart("dbg: mdscr probe 0x");
        put_hex64(md);
        puts_uart("\n");
    }
    puts_uart(BANNER);
    fdt_check();
    puts_uart("uart irq on\n");
    puts_uart("virtio blk on\n");
    puts_uart(PROMPT);

    for (;;) {
        char c = uart_getc();

        if (c == '\r' || c == '\n') {
            unsigned int i;
            int handled = 0;

            uart_putc('\n');
            linebuf[idx] = '\0';
            for (i = 0; i < sizeof(guest_cmds) / sizeof(guest_cmds[0]); i++) {
                if (streq(linebuf, guest_cmds[i].name)) {
                    guest_cmds[i].fn();
                    handled = 1;
                    break;
                }
            }
            if (handled) {
                /* dispatched via guest_cmds[] */
            } else if (starts(linebuf, "sleep")) {
                unsigned int secs = 2;

                if (linebuf[5] == ' ' && linebuf[6] >= '1' && linebuf[6] <= '9'
                    && linebuf[7] == '\0')
                    secs = (unsigned int)(linebuf[6] - '0');
                else if (linebuf[5] != '\0')
                    secs = 0;
                if (secs == 0) {
                    puts_uart("usage: sleep [1-9]\n");
                } else {
                    puts_uart("sleeping...\n");
                    vtimer_arm_seconds(secs);
                    while (!wake_count)
                        __asm__ volatile("wfi" ::: "memory");
                    wake_count = 0;
                    puts_uart("slept (vtimer irq)\n");
                }
            } else if (starts(linebuf, "echo ")) {
                puts_uart(linebuf + 5);
                puts_uart("\n");
            } else if (linebuf[0]) {
                puts_uart("guest: unknown command (try help)\n");
            }
            idx = 0;
            puts_uart(PROMPT);
        } else if ((c == 0x7f || c == '\b') && idx > 0) {
            idx--;
            puts_uart("\b \b");
        } else if (idx < GBUF_MAX - 1 && c >= 0x20 && c < 0x7f) {
            linebuf[idx++] = c;
            uart_putc(c);
        }
    }
}
