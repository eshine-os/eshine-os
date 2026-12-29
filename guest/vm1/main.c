/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include "miniuart.h"
#include "virtio.h"
#include "gic.h"
#include "hvc.h"
#include "timer.h"
#include "fdt.h"
#include "xvm.h"

#include "vgic_test.h"
#include "print.h"

#define BANNER "eshine-guest VM1 @EL1 via stage-2 (vuart @trap)\n"
#define PROMPT "vm1> "

#define GBUF_MAX 128

static char linebuf[GBUF_MAX];
static volatile unsigned int wake_count;

/* VM1 foreground only. EL2 rechecks pending IRQs on trapped WFI. */
static void irq_mask(void)
{
    __asm__ volatile("msr daifset, #2; isb" ::: "memory");
}

static void irq_unmask(void)
{
    __asm__ volatile("msr daifclr, #2; isb" ::: "memory");
}

static int wait_timer_or_irq(const volatile unsigned int *done, u64 seconds)
{
    irq_mask();
    wake_count = 0;
    vtimer_arm_seconds(seconds);
    while (!wake_count && !(done && *done)) {
        __asm__ volatile("wfi" ::: "memory");
        irq_unmask();
        irq_mask();
    }
    vtimer_disable();
    irq_unmask();
    return !done || *done;
}

int guest_blk_wait(const volatile unsigned int *done, u64 seconds)
{
    return wait_timer_or_irq(done, seconds);
}

#define GRX_SIZE 32u
static char grx[GRX_SIZE];
static volatile unsigned int grx_h, grx_t;

static volatile unsigned int rx_drops;
static volatile int rx_discard;

static inline void uart_rx_isr(void)
{
    while (!(uart_read(UART_FR) & FR_RXFE)) {
        unsigned int n = (grx_h + 1) % GRX_SIZE;
        char c = (char)uart_read(UART_DR);

        if (!c)
            continue;
        if (rx_discard || n == grx_t) {
            rx_drops++;
            rx_discard = 1;
            if (c == '\r' || c == '\n') {
                grx_h = grx_t;
                grx[grx_h] = 0;
                grx_h = (grx_h + 1) % GRX_SIZE;
                rx_discard = 0;
            }
        } else {
            grx[grx_h] = c;
            grx_h = n;
        }
    }
}

static inline char uart_getc(void)
{
    for (;;) {
        unsigned int t;

        irq_mask();
        t = grx_t;
        if (t != grx_h) {
            char c = grx[t];
            grx_t = (t + 1) % GRX_SIZE;
            irq_unmask();
            return c;
        }
        __asm__ volatile("wfi" ::: "memory");
        irq_unmask();
    }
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
        vgic_test_irq((unsigned int)iar);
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
    wait_timer_or_irq(0, 1);
    iso_ok = (cntv_cval_a == want_cntv_cval && cntv_cval_b == want_cntv_cval &&
              (cntv_ctl_a & 3ULL) == 3ULL && (cntv_ctl_b & 3ULL) == 3ULL);
    puts_uart(iso_ok ? "cntp cntv-iso OK\n" : "cntp cntv-iso FAIL\n");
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

    u64 start = vtimer_now(), limit = 3 * vtimer_freq();
    u64 seq;

    puts_uart("xvm: waiting for vm0...\n");
    while (w->ack == (seq = w->seq)) {
        if (vtimer_now() - start >= limit) {
            puts_uart("xvm: timeout\n");
            return;
        }
    }
    __asm__ volatile("dmb ishld" ::: "memory");
    puts_uart("xvm: got '");
    uart_putn(w->text, sizeof(w->text));
    puts_uart("' seq=0x");
    put_hex64(seq);
    uart_putc('\n');
    __asm__ volatile("dmb ish" ::: "memory");
    w->ack = seq;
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

static int disk_op(u32 type, char *buf)
{
    int status = virtio_blk_rw(type, 7, buf, 2);

    if (status) {
        puts_uart("blk error status=0x");
        put_hex64((u64)status);
        uart_putc('\n');
    }
    return status == 0;
}

static void cmd_dwrite(void)
{
    static const char message[] = "ESHINE-BLK-persist";
    char data[512];

    for (unsigned int i = 0; i < sizeof(data); i++)
        data[i] = i < sizeof(message) ? message[i] : 0;

    if (disk_op(1, data))
        puts_uart("blk wrote\n");
}

static void cmd_dread(void)
{
    char data[512];

    if (disk_op(0, data)) {
        puts_uart("blk read: ");
        uart_putn(data, sizeof(data));
        uart_putc('\n');
    }
}

extern void guest_a32_sync_gadget(void);
extern void guest_a32_irq_gadget(void);

static void enter_a32_probe(const char *label, void (*gadget)(void), u64 arg0)
{
    u64 pfr0;

    __asm__ volatile("mrs %0, id_aa64pfr0_el1" : "=r"(pfr0));
    if ((pfr0 & 0xFUL) != 2UL) {
        puts_uart("a32 unsupported by cpu\n");
        return;
    }
    puts_uart(label);
    __asm__ volatile(
        "msr elr_el1, %0\n\t"
        "msr spsr_el1, %1\n\t"
        "mov x0, %2\n\t"
        "isb\n\t"
        "eret"
        :: "r"((u64)gadget), "r"(0x10UL), "r"(arg0)
        : "x0", "memory");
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

static void cmd_el1fault(void)
{
    __asm__ volatile(".inst 0"); /* Permanently undefined, taken locally at EL1. */
}

static void cmd_help(void);

static const struct {
    const char *name;
    void (*fn)(void);
    const char *description;
} guest_cmds[] = {
    { "help", cmd_help, "list commands" },
    { "exit", cmd_exit, "stop VM" },
    { "yield", cmd_yield, "pause VM" },
    { "smctest", cmd_smctest, "SMC denial" },
    { "cntptest", cmd_cntptest, "timer isolation" },
    { "vgictest", cmd_vgictest, "SPI burst" },
    { "vgicprio", cmd_vgicprio, "priority and nesting" },
    { "vgicyield", cmd_vgicyield, "yield in IRQ" },
    { "vgicdrop", cmd_vgicdrop, "72 SPI burst" },
    { "selftest", cmd_selftest, "arithmetic" },
    { "host", cmd_host, "release console" },
    { "xvm", cmd_xvm, "receive VM0 message" },
    { "spin", cmd_spin, "preemption" },
    { "dwrite", cmd_dwrite, "write sector 7" },
    { "dread", cmd_dread, "read sector 7" },
    { "el1fault", cmd_el1fault, "FAULT: record EL1 syndrome and park" },
    { "fault", cmd_fault, "FAULT: unmapped read" },
    { "a32sync", cmd_a32sync, "FAULT: A32 sync" },
    { "a32irq", cmd_a32irq, "FAULT: A32 IRQ" },
};

#define CMD_COUNT (sizeof(guest_cmds) / sizeof(guest_cmds[0]))

static void cmd_help(void)
{
    puts_uart("Commands: echo <text>  sleep [1-9]\n");
    for (unsigned int i = 0; i < CMD_COUNT; i++) {
        puts_uart(guest_cmds[i].name);
        puts_uart("  ");
        puts_uart(guest_cmds[i].description);
        uart_putc('\n');
    }
    puts_uart("Console: Ctrl-^ then 0/1/2 switches VM, Ctrl-] returns to host.\n");
}

static void dispatch(void)
{
    for (unsigned int i = 0; i < CMD_COUNT; i++) {
        if (streq(linebuf, guest_cmds[i].name)) {
            guest_cmds[i].fn();
            return;
        }
    }
    if (starts(linebuf, "sleep")) {
        unsigned int secs = 2;

        if (linebuf[5] == ' ' && linebuf[6] >= '1' && linebuf[6] <= '9' && !linebuf[7])
            secs = linebuf[6] - '0';
        else if (linebuf[5]) {
            puts_uart("usage: sleep [1-9]\n");
            return;
        }
        puts_uart("sleeping...\n");
        wait_timer_or_irq(0, secs);
        puts_uart("slept (vtimer irq)\n");
    } else if (starts(linebuf, "echo ")) {
        puts_uart(linebuf + 5);
        uart_putc('\n');
    } else if (*linebuf) {
        puts_uart("guest: unknown command (try help)\n");
    }
}

void guest_exception(u64 vector, u64 esr, u64 elr, u64 far, u64 spsr)
{
    puts_uart("guest exception vector=");
    put_dec(vector);
    puts_uart(" ESR=");
    put_hex64(esr);
    puts_uart(" ELR=");
    put_hex64(elr);
    puts_uart(" FAR=");
    put_hex64(far);
    puts_uart(" SPSR=");
    put_hex64(spsr);
    uart_putc('\n');
    for (;;)
        __asm__ volatile("wfi");
}

void guest_main(void)
{
    unsigned int idx = 0;
    int invalid = 0, blk_ok;

    if (!uart_pl011_init() || !gic_dist_init())
        for (;;)
            __asm__ volatile("wfi");
    gic_guest_enable();
    blk_ok = virtio_blk_init();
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
    puts_uart(blk_ok ? "virtio blk on\n" : "virtio blk unavailable\n");
    puts_uart(PROMPT);

    for (;;) {
        char c = uart_getc();

        if (!c || c == '\r' || c == '\n') {
            uart_putc('\n');
            linebuf[idx] = 0;
            if (!c || invalid) {
                puts_uart("input overflow, retype line; rx drops=");
                put_dec(rx_drops);
                uart_putc('\n');
            } else {
                dispatch();
            }
            invalid = 0;
            idx = 0;
            puts_uart(PROMPT);
        } else if ((c == 0x7f || c == '\b') && idx > 0) {
            idx--;
            puts_uart("\b \b");
        } else if (c >= 0x20 && c < 0x7f) {
            if (idx == GBUF_MAX - 1) {
                invalid = 1;
                continue;
            }
            linebuf[idx++] = c;
            uart_putc(c);
        }
    }
}
