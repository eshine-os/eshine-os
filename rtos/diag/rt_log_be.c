/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "miniuart.h"
#include "eshine_log.h"

unsigned long long log_clock_us(void)
{
    unsigned long long freq, now;

    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(now));
    return now / (freq / 1000000ULL);
}

void log_emit_char(char c)
{
    uart_putc(c);
}

void log_emit_str(const char *s, unsigned int len)
{
    rt_puts_n(s, len);
}

void log_emit_panic_char(char c)
{
    uart_putc(c);
}

static unsigned long log_ring_lk;

/* Keep one extra KiB so a panic interrupting a writer can use the last
 * committed tail without reacquiring the log lock. */
static char tail_ring[2048];
static u64 tail_head;

u32 rt_log_tail(char *out)
{
    u64 head = __atomic_load_n(&tail_head, __ATOMIC_ACQUIRE);
    u32 n = head < 1024 ? (u32)head : 1024;

    for (u32 i = 0; i < n; i++)
        out[i] = __atomic_load_n(&tail_ring[(head - n + i) % 2048],
                                 __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (__atomic_load_n(&tail_head, __ATOMIC_RELAXED) - head > 1024) {
        fd_zero(out, n);
        return 0;
    }
    return n;
}

void log_ring_store(const char *buf, unsigned int len, unsigned int level,
                    const char *mod, unsigned long long ts_us)
{
    u64 d = rt_spin_lock(&log_ring_lk);

    (void)level; (void)mod; (void)ts_us;
    eshine_log_ring_raw(buf, len);
    u64 head = __atomic_load_n(&tail_head, __ATOMIC_RELAXED);
    for (u32 i = 0; i < len; i++)
        __atomic_store_n(&tail_ring[(head + i) % 2048], buf[i], __ATOMIC_RELAXED);
    __atomic_store_n(&tail_head, head + len, __ATOMIC_RELEASE);
    rt_spin_unlock(&log_ring_lk, d);
}

LOG_MODULE_REGISTER("elog");

static int level_by_word(const char *s, unsigned int len)
{
    static const char *names[6] = { "off", "err", "wrn", "inf", "dbg", "trc" };
    unsigned int i;

    if (len == 1 && s[0] >= '0' && s[0] <= '5')
        return s[0] - '0';
    for (i = 0; i < 6; i++) {
        const char *n = names[i];
        unsigned int j = 0;

        while (j < len && n[j] && n[j] == s[j])
            j++;
        if (j == len && n[j] == 0)
            return (int)i;
    }
    return -1;
}

static void mod_count_cb(const char *name, unsigned int level, void *u)
{
    (void)name; (void)level;
    (*(unsigned int *)u)++;
}

unsigned int rt_log_mod_count(void)
{
    unsigned int n = 0;

    log_list_modules(mod_count_cb, &n);
    return n;
}

static int log_cancel(void)
{
    if (rt_cur->proc && (rt_cur->proc->console_shell ||
                        rt_console_foreground(rt_cur->proc)) && rt_take_ctrl_c()) {
        rt_puts("^C\n");
        return 1;
    }
    return 0;
}

void k_logdemo(u64 n)
{
    eshine_log_ratelimit_t rl = { 0 };
    unsigned int i, pass = 0;
    u64 rep;

    if (n == 0)
        n = 1;
    for (rep = 0; rep < n; rep++) {
        if (log_cancel())
            break;
        LOG_ERR("logdemo err line %d\n", 1);
        LOG_WRN("logdemo wrn line %d\n", 2);
        LOG_INF("logdemo inf line %d\n", 3);
        LOG_DBG("logdemo dbg line %d\n", 4);
        LOG_TRC("logdemo trc line %d\n", 5);
        for (i = 0; i < 10; i++)
            if (eshine_log_ratelimit(&rl, 1000000, 3))
                pass++;
        LOG_INF("ratelimit pass=%u suppressed=%u\n", pass, rl.suppressed);
    }
}

void k_loglevel_args(const char *uargs)
{
    char w1[16], w2[16];
    unsigned int n1 = 0, n2 = 0;

    while (*uargs == ' ')
        uargs++;
    while (uargs[n1] && uargs[n1] != ' ' && n1 < sizeof(w1) - 1)
        n1++;
    {
        unsigned int j;

        for (j = 0; j < n1; j++)
            w1[j] = uargs[j];
        w1[j] = 0;
    }
    uargs += n1;
    while (*uargs == ' ')
        uargs++;
    while (uargs[n2] && uargs[n2] != ' ' && n2 < sizeof(w2) - 1)
        n2++;
    {
        unsigned int j;

        for (j = 0; j < n2; j++)
            w2[j] = uargs[j];
        w2[j] = 0;
    }
    if (n1 == 0) {
        rt_puts("usage: loglevel <lvl> | loglevel <mod> <lvl>\n");
        return;
    }
    if (n2 == 0) {
        int lvl = level_by_word(w1, n1);

        if (lvl < 0) {
            rt_puts("loglevel: unknown level\n");
            return;
        }
        log_set_global_level((eshine_log_level_t)lvl);
        rt_puts("loglevel: global ");
        rt_puts(eshine_log_level_str((eshine_log_level_t)lvl));
        rt_puts("\n");
        return;
    }
    {
        int lvl = level_by_word(w2, n2);

        if (lvl < 0) {
            rt_puts("loglevel: unknown level\n");
            return;
        }
        if (log_level_set(w1, (eshine_log_level_t)lvl) < 0) {
            rt_puts("loglevel: no such module\n");
            return;
        }
        rt_puts("loglevel: ");
        rt_puts(w1);
        rt_puts(" ");
        rt_puts(eshine_log_level_str((eshine_log_level_t)lvl));
        rt_puts("\n");
    }
}

static void logmod_cb(const char *name, unsigned int level, void *u)
{
    (void)u;
    rt_puts("  ");
    rt_puts(name);
    rt_puts(": ");
    rt_puts(eshine_log_level_str((eshine_log_level_t)level));
    rt_puts("\n");
}

void k_logmods(void)
{
    rt_puts("log mods:\n");
    log_list_modules(logmod_cb, NULL);
    rt_puts("  global: ");
    rt_puts(eshine_log_level_str(log_get_global_level()));
    rt_puts("\n");
}

static void dump_char(char c)
{
    uart_putc(c);
}

void k_logdump(void)
{
    rt_puts("logdump: --- ring start ---\n");
    if (!log_dump_until(dump_char, log_cancel))
        rt_puts("logdump: --- ring end ---\n");
}
