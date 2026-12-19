/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include "miniuart.h"
#include "virtio.h"
#include "gic.h"
#include "hvc.h"
#include "timer.h"
#include "fdt.h"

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
/* Keep the sequence and acknowledgement fields in sync with rt_xvm.c. */
struct xvm_win {
    volatile u64 seq;
    volatile u64 ack;
    char text[64];
};
static volatile unsigned int wake_count;
static volatile unsigned int vgic_test_seen[4];
static volatile unsigned int vgic_test_count;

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
        unsigned int idx = (unsigned int)(iar - 32UL);

        vgic_test_seen[idx >> 5] |= 1u << (idx & 31u);
        vgic_test_count++;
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
    unsigned long addr = VGICD_BASE + off;
    unsigned int v;

    __asm__ volatile("ldrb %w0, [%1]" : "=r"(v) : "r"(addr));
    return (unsigned char)v;
}

static void vgicd_write8(unsigned long off, unsigned char v)
{
    unsigned long addr = VGICD_BASE + off;

    __asm__ volatile("strb %w0, [%1]" :: "r"((unsigned int)v), "r"(addr) : "memory");
}

static u64 vgicd_read64(unsigned long off)
{
    unsigned long addr = VGICD_BASE + off;
    u64 v;

    __asm__ volatile("ldr %0, [%1]" : "=r"(v) : "r"(addr));
    return v;
}

static void vgicd_write64(unsigned long off, u64 v)
{
    unsigned long addr = VGICD_BASE + off;

    __asm__ volatile("str %0, [%1]" :: "r"(v), "r"(addr) : "memory");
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

void guest_main(void)
{
    unsigned int idx = 0;

    uart_pl011_init();
    gic_dist_init();
    gic_guest_enable();
    virtio_blk_init();
    {
        unsigned long md = 0, want = 0x5678UL;
        char hex[17];
        int i;

        __asm__ volatile("msr mdscr_el1, %0" :: "r"(want));
        __asm__ volatile("mrs %0, mdscr_el1" : "=r"(md));
        for (i = 15; i >= 0; i--) {
            hex[i] = "0123456789abcdef"[md & 0xFUL];
            md >>= 4;
        }
        hex[16] = '\0';
        puts_uart("dbg: mdscr probe 0x");
        puts_uart(hex);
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
            uart_putc('\n');
            linebuf[idx] = '\0';
            if (streq(linebuf, "exit")) {
                hvc_exit();
            } else if (streq(linebuf, "yield")) {
                puts_uart("yielding...\n");
                hvc_yield();
                puts_uart("resumed\n");
            } else if (streq(linebuf, "smctest")) {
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
            } else if (streq(linebuf, "cntptest")) {
                cmd_cntptest();
            } else if (streq(linebuf, "vgictest")) {
                cmd_vgictest();
            } else if (streq(linebuf, "selftest")) {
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
            } else if (streq(linebuf, "host")) {
                puts_uart("releasing console...\n");
                hvc_host();
            } else if (streq(linebuf, "xvm")) {
                struct xvm_win *w = (struct xvm_win *)0x41200000UL;

                puts_uart("xvm: waiting for vm0...\n");
                while (w->ack == w->seq)
                    __asm__ volatile("" ::: "memory");
                __asm__ volatile("dmb ishld" ::: "memory");
                puts_uart("xvm: got '");
                puts_uart(w->text);
                puts_uart("' seq=0x");
                {
                    char hex[20];
                    u64 v = w->seq;
                    int k;

                    for (k = 15; k >= 0; k--) {
                        hex[k] = "0123456789abcdef"[v & 0xF];
                        v >>= 4;
                    }
                    hex[16] = '\0';
                    puts_uart(hex);
                }
                uart_putc('\n');
                w->ack = w->seq;
                puts_uart("xvm: acked\n");
            } else if (streq(linebuf, "spin")) {
                u64 cnt = 3000000000ULL;

                puts_uart("spinning...\n");
                while (cnt > 0) {
                    cnt--;
                    __asm__ volatile("" ::: "memory");
                }
                puts_uart("spun 3G iters (preempted ok)\n");
            } else if (streq(linebuf, "dwrite")) {
                char *p = g_data;
                const char *msg = "ESHINE-BLK-persist";

                while (*msg)
                    *p++ = *msg++;
                virtio_blk_do(1);
                puts_uart("blk wrote\n");
            } else if (streq(linebuf, "dread")) {
                g_data[0] = 0;
                virtio_blk_do(0);
                puts_uart("blk read: ");
                puts_uart(g_data);
                puts_uart("\n");
            } else if (streq(linebuf, "fault")) {
                puts_uart("triggering unmapped read...\n");
                (void)*(volatile u64 *)0x30000000UL;
                puts_uart("unreachable\n");
            } else if (starts(linebuf, "echo ")) {
                puts_uart(linebuf + 5);
                puts_uart("\n");
            } else if (linebuf[0]) {
                puts_uart("guest: try echo <text> | sleep | spin | dwrite | dread | host | exit\n");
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
