/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include "eshine_log.h"

__attribute__((weak)) unsigned long long log_clock_us(void) { return 0; }
__attribute__((weak)) void log_emit_char(char c) { (void)c; }
__attribute__((weak)) void log_emit_str(const char *s, unsigned int len)
{
    unsigned int i;

    if (!s)
        return;
    for (i = 0; i < len; i++)
        log_emit_char(s[i]);
}
__attribute__((weak)) void log_emit_panic_char(char c) { log_emit_char(c); }
__attribute__((weak)) void log_halt(void)
{
#if defined(__aarch64__)
    for (;;) __asm__ volatile("wfi");
#else
    for (;;) {}
#endif
}

eshine_log_module_t eshine_log_default_mod = {
    .name = "default", .level = ES_LOG_LEVEL_DEFAULT,
};

__attribute__((weak)) extern eshine_log_module_t __start_eshine_log_mods[];
__attribute__((weak)) extern eshine_log_module_t __stop_eshine_log_mods[];

static int mod_eq(const char *a, const char *b)
{
    while (*a && *b && *a == *b) { a++; b++; }
    return *a == 0 && *b == 0;
}

int log_level_set(const char *module_name, eshine_log_level_t lvl)
{
    eshine_log_module_t *m = __start_eshine_log_mods;
    eshine_log_module_t *end = __stop_eshine_log_mods;

    if (!module_name) {
        eshine_log_default_mod.level = (unsigned char)lvl;
        return 0;
    }
    if (!m || !end || (unsigned long)end <= (unsigned long)m)
        return -1;
    for (; m < end; m++)
        if (m->name && mod_eq(m->name, module_name)) {
            m->level = (unsigned char)lvl;
            return 0;
        }
    return -1;
}

void log_list_modules(log_module_cb_t cb, void *u)
{
    eshine_log_module_t *m = __start_eshine_log_mods;
    eshine_log_module_t *end = __stop_eshine_log_mods;

    if (!cb || !m || !end || (unsigned long)end <= (unsigned long)m)
        return;
    for (; m < end; m++)
        if (m->name)
            cb(m->name, m->level, u);
}

unsigned char eshine_log_global_level = ES_LOG_LEVEL_DEFAULT;

void log_set_global_level(eshine_log_level_t lvl) { eshine_log_global_level = (unsigned char)lvl; }
eshine_log_level_t log_get_global_level(void) { return (eshine_log_level_t)eshine_log_global_level; }

const char *eshine_log_level_str(eshine_log_level_t lvl)
{
    switch (lvl) {
    case ES_LOG_ERR: return "err";
    case ES_LOG_WRN: return "wrn";
    case ES_LOG_INF: return "inf";
    case ES_LOG_DBG: return "dbg";
    case ES_LOG_TRC: return "trc";
    default:         return "off";
    }
}

static int put_str(char *p, unsigned int *off, unsigned int sz, const char *s)
{
    while (s && *s && *off + 1 < sz)
        p[(*off)++] = *s++;
    return 0;
}

static void put_ch(char *p, unsigned int *off, unsigned int sz, char c)
{
    if (*off + 1 < sz)
        p[(*off)++] = c;
}

static void put_u64(char *p, unsigned int *off, unsigned int sz,
                    unsigned long long v, unsigned int base, int upper, int neg)
{
    char tmp[24];
    int n = 0;
    static const char lo[] = "0123456789abcdef";
    static const char up[] = "0123456789ABCDEF";
    const char *dig = upper ? up : lo;

    if (v == 0)
        tmp[n++] = '0';
    while (v) { tmp[n++] = dig[v % base]; v /= base; }
    if (neg && *off + 1 < sz)
        p[(*off)++] = '-';
    while (n > 0 && *off + 1 < sz)
        p[(*off)++] = tmp[--n];
}

#define VA_GET_UNSIGNED(ap, lcount, is_size) \
    ((is_size) ? (unsigned long long)__builtin_va_arg((ap), __SIZE_TYPE__) : \
     (lcount) >= 2 ? __builtin_va_arg((ap), unsigned long long) : \
     (lcount) == 1 ? (unsigned long long)__builtin_va_arg((ap), unsigned long) : \
                     (unsigned long long)__builtin_va_arg((ap), unsigned int))

#define VA_GET_SIGNED(ap, lcount, is_size) \
    ((is_size) ? (long long)__builtin_va_arg((ap), __PTRDIFF_TYPE__) : \
     (lcount) >= 2 ? __builtin_va_arg((ap), long long) : \
     (lcount) == 1 ? (long long)__builtin_va_arg((ap), long) : \
                     (long long)__builtin_va_arg((ap), int))

__attribute__((weak)) int log_vsnprintf(char *buf, unsigned int sz,
                                        const char *fmt, __builtin_va_list ap)
{
    unsigned int off = 0;

    if (!buf || sz == 0)
        return 0;
    buf[0] = 0;
    while (*fmt && off + 1 < sz) {
        if (*fmt != '%') { buf[off++] = *fmt++; continue; }
        fmt++;
        if (*fmt == '%') { buf[off++] = *fmt++; continue; }
        int lcount = 0;
        int is_size = 0;
        while (*fmt == 'l' || *fmt == 'z') {
            if (*fmt == 'l') lcount++;
            else is_size = 1;
            fmt++;
        }
        switch (*fmt) {
        case 'd': case 'i': {
            long long v = VA_GET_SIGNED(ap, lcount, is_size);
            if (v < 0)
                put_u64(buf, &off, sz, 0ULL - (unsigned long long)v, 10, 0, 1);
            else
                put_u64(buf, &off, sz, (unsigned long long)v, 10, 0, 0);
            fmt++;
            break;
        }
        case 'u':
            put_u64(buf, &off, sz, VA_GET_UNSIGNED(ap, lcount, is_size), 10, 0, 0);
            fmt++;
            break;
        case 'x':
            put_u64(buf, &off, sz, VA_GET_UNSIGNED(ap, lcount, is_size), 16, 0, 0);
            fmt++;
            break;
        case 'X':
            put_u64(buf, &off, sz, VA_GET_UNSIGNED(ap, lcount, is_size), 16, 1, 0);
            fmt++;
            break;
        case 'p':
            put_str(buf, &off, sz, "0x");
            put_u64(buf, &off, sz, (unsigned long long)(__UINTPTR_TYPE__)__builtin_va_arg(ap, void *), 16, 0, 0);
            fmt++;
            break;
        case 's':
            put_str(buf, &off, sz, __builtin_va_arg(ap, const char *));
            fmt++;
            break;
        case 'c':
            put_ch(buf, &off, sz, (char)__builtin_va_arg(ap, int));
            fmt++;
            break;
        case 0:
            continue;
        default:
            put_ch(buf, &off, sz, '%');
            put_ch(buf, &off, sz, *fmt++);
            break;
        }
    }
    buf[off] = 0;
    return (int)off;
}

#define ES_LINE_MAX 256
#define ES_MOD_W    8

struct log_cursor {
    char *buf;
    unsigned int off;
    unsigned int sz;
};

static void cur_putc(struct log_cursor *c, char ch)
{
    if (c->off + 1 < c->sz)
        c->buf[c->off++] = ch;
}

static void cur_puts(struct log_cursor *c, const char *s)
{
    while (s && *s && c->off + 1 < c->sz)
        c->buf[c->off++] = *s++;
}

static void cur_put_2d(struct log_cursor *c, unsigned int v)
{
    static const char dig[] = "0123456789";

    cur_putc(c, dig[(v / 10) % 10]);
    cur_putc(c, dig[v % 10]);
}

static void cur_put_3d(struct log_cursor *c, unsigned int v)
{
    static const char dig[] = "0123456789";

    cur_putc(c, dig[(v / 100) % 10]);
    cur_putc(c, dig[(v / 10) % 10]);
    cur_putc(c, dig[v % 10]);
}

static void fmt_ts(struct log_cursor *c, unsigned long long us)
{
    unsigned int h  = (unsigned int)((us / 3600000000ULL) % 24);
    unsigned int m  = (unsigned int)((us /   60000000ULL) % 60);
    unsigned int s  = (unsigned int)((us /    1000000ULL) % 60);
    unsigned int ms = (unsigned int)((us /       1000ULL) % 1000);
    unsigned int uu = (unsigned int)(us % 1000ULL);

    cur_putc(c, '[');
    cur_put_2d(c, h);
    cur_putc(c, ':');
    cur_put_2d(c, m);
    cur_putc(c, ':');
    cur_put_2d(c, s);
    cur_putc(c, '.');
    cur_put_3d(c, ms);
    cur_putc(c, ',');
    cur_put_3d(c, uu);
    cur_puts(c, "] ");
}

static void fmt_mod(struct log_cursor *c, const char *name)
{
    unsigned int start = c->off;

    cur_puts(c, name ? name : "?");
    while (c->off - start < ES_MOD_W && c->off + 1 < c->sz)
        c->buf[c->off++] = ' ';
}

#define ES_RING_SIZE (32 * 1024)
#define ES_RING_MASK (ES_RING_SIZE - 1u)
_Static_assert((ES_RING_SIZE & ES_RING_MASK) == 0u,
               "ES_RING_SIZE must be a power of two");

static char         g_ring[ES_RING_SIZE];
static unsigned int g_ring_len;
static unsigned int g_ring_total;

void eshine_log_ring_raw(const char *buf, unsigned int len)
{
    unsigned int i;

    if (!buf || len == 0)
        return;
    for (i = 0; i < len; i++) {
        g_ring[(g_ring_total + i) & ES_RING_MASK] = buf[i];
        if (g_ring_len < ES_RING_SIZE)
            g_ring_len++;
    }
    g_ring_total += len;
}

__attribute__((weak)) void log_ring_store(const char *buf, unsigned int len,
                                          unsigned int level, const char *mod,
                                          unsigned long long ts_us)
{
    (void)level; (void)mod; (void)ts_us;
    eshine_log_ring_raw(buf, len);
}

int log_dump_until(void (*emit)(char), int (*cancel)(void))
{
    unsigned int start = (g_ring_total - g_ring_len) & ES_RING_MASK;
    unsigned int i;

    if (!emit)
        return 0;
    for (i = 0; i < g_ring_len; i++) {
        if (cancel && !(i & 31u) && cancel())
            return 1;
        emit(g_ring[(start + i) & ES_RING_MASK]);
    }
    return 0;
}

void log_dump_ring(void (*emit)(char))
{
    log_dump_until(emit, 0);
}

__attribute__((weak)) void log_ring_lock(void) { }
__attribute__((weak)) void log_ring_unlock(void) { }

/*
 * Callers must poll before unread output reaches UINT_MAX - ES_RING_SIZE
 * bytes so modular distance stays unambiguous across 32-bit wraparound.
 */
unsigned int eshine_log_ring_delta(char *dst, unsigned int dstsz,
                                   unsigned int *cursor)
{
    unsigned int total = g_ring_total;
    unsigned int behind, avail, n, i;

    if (!dst || !dstsz || !cursor)
        return 0;
    behind = total - *cursor;
    if (behind > g_ring_len)
        *cursor = total - g_ring_len;
    avail = total - *cursor;
    n = avail < dstsz ? avail : dstsz;
    /* The byte count wraps at the same ring offset as the write position. */
    for (i = 0; i < n; i++)
        dst[i] = g_ring[(*cursor + i) & ES_RING_MASK];
    *cursor += n;
    return n;
}

void eshine_log_vemit(eshine_log_module_t *mod, eshine_log_level_t lvl,
                      const char *file, int line, const char *func,
                      const char *fmt, __builtin_va_list ap)
{
    char msg[ES_LINE_MAX];
    char ln[ES_LINE_MAX];
    struct log_cursor c = { .buf = ln, .off = 0, .sz = sizeof(ln) };
    unsigned long long ts;
    const char *lvl_str;

    if (!mod)
        mod = &eshine_log_default_mod;
    if (!eshine_log_enabled(mod, lvl))
        return;
    (void)file; (void)line; (void)func;

    ts = log_clock_us();
    log_vsnprintf(msg, sizeof(msg), fmt, ap);
    msg[sizeof(msg) - 1] = 0;

    lvl_str = eshine_log_level_str(lvl);
    fmt_ts(&c, ts);
    cur_putc(&c, '<');
    cur_puts(&c, lvl_str);
    cur_puts(&c, "> ");
    fmt_mod(&c, mod->name);
    cur_puts(&c, ": ");
    cur_puts(&c, msg);
    c.buf[c.off] = 0;

    log_ring_store(c.buf, c.off, (unsigned int)lvl, mod->name, ts);
    log_emit_str(c.buf, c.off);
}

void eshine_log_emit(eshine_log_module_t *mod, eshine_log_level_t lvl,
                     const char *file, int line, const char *func,
                     const char *fmt, ...)
{
    __builtin_va_list ap;

    __builtin_va_start(ap, fmt);
    eshine_log_vemit(mod, lvl, file, line, func, fmt, ap);
    __builtin_va_end(ap);
}

int eshine_log_ratelimit(eshine_log_ratelimit_t *rl,
                         unsigned int interval_us, unsigned int burst)
{
    unsigned long long now;

    if (!rl)
        return 1;
    now = log_clock_us();
    if (!rl->initialized) {
        rl->window_start_us = now;
        rl->initialized = 1;
    }
    if (now - rl->window_start_us >= interval_us) {
        rl->window_start_us = now;
        rl->emitted = 0;
    }
    if (rl->emitted < burst) {
        rl->emitted++;
        return 1;
    }
    rl->suppressed++;
    return 0;
}

static void panic_str(const char *s)
{
    while (s && *s)
        log_emit_panic_char(*s++);
}

static void panic_u64(unsigned long long v)
{
    char tmp[24];
    int n = 0;

    if (v == 0)
        tmp[n++] = '0';
    while (v) { tmp[n++] = "0123456789"[v % 10]; v /= 10; }
    while (n > 0)
        log_emit_panic_char(tmp[--n]);
}

void eshine_log_panic(const char *file, int line, const char *func,
                      const char *fmt, ...)
{
    char msg[ES_LINE_MAX];
    __builtin_va_list ap;

    __builtin_va_start(ap, fmt);
    log_vsnprintf(msg, sizeof(msg), fmt, ap);
    __builtin_va_end(ap);
    msg[sizeof(msg) - 1] = 0;

    panic_str("\n=== ESHINE PANIC ===\n");
    panic_str("panic: ");
    panic_str(msg);
    panic_str(" at ");
    panic_str(file ? file : "?");
    panic_str(":");
    panic_u64((unsigned long long)line);
    panic_str(" (");
    panic_str(func ? func : "?");
    panic_str(")\n--- log ring ---\n");
    log_dump_ring(log_emit_panic_char);
    panic_str("--- ring end ---\n");

    log_halt();
}
