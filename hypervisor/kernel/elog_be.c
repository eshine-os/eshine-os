/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "kernel/include/types.h"
#include "kernel/include/console.h"
#include "kernel/include/shell.h"
#include "drivers/include/uart.h"
#include "eshine_log.h"

unsigned long long log_clock_us(void)
{
    static unsigned long long freq;
    unsigned long long now;

    if (!freq)
        __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(now));
    return now / (freq / 1000000ULL);
}

void log_emit_char(char c)
{
    console_putc(c);
}

void log_emit_str(const char *s, unsigned int len)
{
    unsigned int i;

    console_lock();
    for (i = 0; s && i < len; i++) {
        if (s[i] == '\n')
            uart_putc('\r');
        uart_putc(s[i]);
    }
    console_unlock();
}

void log_emit_panic_char(char c)
{
    if (c == '\n')
        uart_putc('\r');
    uart_putc(c);
}

void log_ring_store(const char *buf, unsigned int len, unsigned int level,
                    const char *mod, unsigned long long ts_us)
{
    (void)level; (void)mod; (void)ts_us;
    console_lock();
    eshine_log_ring_raw(buf, len);
    console_unlock();
}

LOG_MODULE_REGISTER("elog");

static void mod_count_cb(const char *name, unsigned int level, void *u)
{
    (void)name; (void)level;
    (*(unsigned int *)u)++;
}

unsigned int elog_mod_count(void)
{
    unsigned int n = 0;

    log_list_modules(mod_count_cb, &n);
    return n;
}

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

void elog_logdemo(void)
{
    eshine_log_ratelimit_t rl = { 0 };
    unsigned int i, pass = 0;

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

static void logmod_cb(const char *name, unsigned int level, void *u)
{
    (void)u;
    console_puts("  ");
    console_puts(name);
    console_puts(": ");
    console_puts(eshine_log_level_str((eshine_log_level_t)level));
    console_puts("\n");
}

static void show_log_levels(void)
{
    console_puts("log mods:\n");
    log_list_modules(logmod_cb, NULL);
    console_puts("  global: ");
    console_puts(eshine_log_level_str(log_get_global_level()));
    console_puts("\n");
}

void elog_loglevel_args(const char *args)
{
    char w1[16], w2[16];
    unsigned int n1 = 0, n2 = 0;

    while (*args == ' ')
        args++;
    while (args[n1] && args[n1] != ' ' && n1 < sizeof(w1) - 1)
        n1++;
    {
        unsigned int j;

        for (j = 0; j < n1; j++)
            w1[j] = args[j];
        w1[j] = 0;
    }
    args += n1;
    while (*args == ' ')
        args++;
    while (args[n2] && args[n2] != ' ' && n2 < sizeof(w2) - 1)
        n2++;
    {
        unsigned int j;

        for (j = 0; j < n2; j++)
            w2[j] = args[j];
        w2[j] = 0;
    }
    if (n1 == 0) {
        show_log_levels();
        return;
    }
    if (n2 == 0) {
        int lvl = level_by_word(w1, n1);

        if (lvl < 0) {
            console_puts("loglevel: unknown level\n");
            return;
        }
        log_set_global_level((eshine_log_level_t)lvl);
        console_puts("loglevel: global ");
        console_puts(eshine_log_level_str((eshine_log_level_t)lvl));
        console_puts("\n");
        return;
    }
    {
        int lvl = level_by_word(w2, n2);

        if (lvl < 0) {
            console_puts("loglevel: unknown level\n");
            return;
        }
        if (log_level_set(w1, (eshine_log_level_t)lvl) < 0) {
            console_puts("loglevel: no such module\n");
            return;
        }
        console_puts("loglevel: ");
        console_puts(w1);
        console_puts(" ");
        console_puts(eshine_log_level_str((eshine_log_level_t)lvl));
        console_puts("\n");
    }
}

static void dump_char(char c)
{
    console_putc(c);
}

void elog_logdump(void)
{
    console_puts("logdump: --- ring start ---\n");
    if (!log_dump_until(dump_char, shell_interrupted))
        console_puts("logdump: --- ring end ---\n");
}
