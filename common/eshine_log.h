/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_LOG_H
#define ESHINE_LOG_H

typedef enum {
    ES_LOG_NONE = 0,
    ES_LOG_ERR  = 1,
    ES_LOG_WRN  = 2,
    ES_LOG_INF  = 3,
    ES_LOG_DBG  = 4,
    ES_LOG_TRC  = 5,
} eshine_log_level_t;

#define ES_LOG_LEVEL_DEFAULT  ES_LOG_INF

const char *eshine_log_level_str(eshine_log_level_t lvl);

typedef struct eshine_log_module {
    const char   *name;
    unsigned char level;
    unsigned char _pad[7];
} eshine_log_module_t;

extern eshine_log_module_t eshine_log_default_mod;

#define ES_LOG_SECTION __attribute__((used, section("eshine_log_mods")))

#define LOG_MODULE_REGISTER(_name) \
    static eshine_log_module_t __eshine_log_mod ES_LOG_SECTION = { \
        .name = (_name), .level = ES_LOG_LEVEL_DEFAULT }

#define ES_LOG_THIS_MODULE  (&__eshine_log_mod)

unsigned long long log_clock_us(void);

void log_emit_char(char c);
void log_emit_str(const char *s, unsigned int len);

void log_emit_panic_char(char c);

int  log_vsnprintf(char *buf, unsigned int sz, const char *fmt, __builtin_va_list ap);

void log_ring_store(const char *buf, unsigned int len, unsigned int level,
                    const char *mod, unsigned long long ts_us);
void eshine_log_ring_raw(const char *buf, unsigned int len);

void eshine_log_emit(eshine_log_module_t *mod, eshine_log_level_t lvl,
                     const char *file, int line, const char *func,
                     const char *fmt, ...)
    __attribute__((format(printf, 6, 7)));
void eshine_log_vemit(eshine_log_module_t *mod, eshine_log_level_t lvl,
                      const char *file, int line, const char *func,
                      const char *fmt, __builtin_va_list ap);

void               log_set_global_level(eshine_log_level_t lvl);
eshine_log_level_t log_get_global_level(void);
int                log_level_set(const char *module_name, eshine_log_level_t lvl);

typedef void (*log_module_cb_t)(const char *name, unsigned int level, void *u);
void log_list_modules(log_module_cb_t cb, void *u);

extern unsigned char eshine_log_global_level;

/*
 * Explicit module mute (ES_LOG_NONE) always wins over the global level.
 * Otherwise allow emission when either the module or global threshold covers
 * the message level.
 */
static inline int eshine_log_enabled(const eshine_log_module_t *mod,
                                     eshine_log_level_t lvl)
{
    unsigned char lv = (unsigned char)lvl;

    if (!mod || lv == ES_LOG_NONE || mod->level == ES_LOG_NONE)
        return 0;
    return mod->level >= lv || eshine_log_global_level >= lv;
}

/* Keep disabled log arguments unevaluated. */
#define ES_LOG_EMIT(lvl, fmt, ...) \
    do { \
        if (eshine_log_enabled(ES_LOG_THIS_MODULE, (lvl))) \
            eshine_log_emit(ES_LOG_THIS_MODULE, (lvl), \
                            __FILE__, __LINE__, __func__, \
                            (fmt), ##__VA_ARGS__); \
    } while (0)

#define LOG_ERR(fmt, ...)  ES_LOG_EMIT(ES_LOG_ERR, (fmt), ##__VA_ARGS__)
#define LOG_WRN(fmt, ...)  ES_LOG_EMIT(ES_LOG_WRN, (fmt), ##__VA_ARGS__)
#define LOG_INF(fmt, ...)  ES_LOG_EMIT(ES_LOG_INF, (fmt), ##__VA_ARGS__)
#define LOG_DBG(fmt, ...)  ES_LOG_EMIT(ES_LOG_DBG, (fmt), ##__VA_ARGS__)
#define LOG_TRC(fmt, ...)  ES_LOG_EMIT(ES_LOG_TRC, (fmt), ##__VA_ARGS__)

typedef struct eshine_log_ratelimit {
    unsigned long long window_start_us;
    unsigned int      emitted;
    unsigned int      suppressed;
    unsigned char     initialized;
} eshine_log_ratelimit_t;

int eshine_log_ratelimit(eshine_log_ratelimit_t *rl,
                         unsigned int interval_us, unsigned int burst);

void eshine_log_panic(const char *file, int line, const char *func,
                      const char *fmt, ...)
    __attribute__((format(printf, 4, 5), noreturn));
void log_halt(void) __attribute__((noreturn));

#define ESHINE_PANIC(fmt, ...) \
    eshine_log_panic(__FILE__, __LINE__, __func__, (fmt), ##__VA_ARGS__)

#define ESHINE_BUG_ON(cond) \
    do { if (cond) ESHINE_PANIC("BUG_ON failed: " #cond); } while (0)

void log_dump_ring(void (*emit)(char));
int log_dump_until(void (*emit)(char), int (*cancel)(void));

void log_ring_lock(void);
void log_ring_unlock(void);

/*
 * The caller holds log_ring_lock. Advance the cursor by the number of bytes
 * copied after skipping overwritten data.
 */
unsigned int eshine_log_ring_delta(char *dst, unsigned int dstsz,
                                   unsigned int *cursor);

#endif /* ESHINE_LOG_H */
