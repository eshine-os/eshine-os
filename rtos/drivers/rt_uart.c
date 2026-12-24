/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "miniuart.h"

#define RRX_SIZE 256u
static char rrx[RRX_SIZE];
static volatile unsigned int rrx_h, rrx_t;
static unsigned long rrx_lk;
static u64 console_generation, active_epoch;

/* A PID can be reused while descendants of an old shell are still alive.
 * Serialize session turnover with the actual dequeue, not just a precheck. */
static bool foreground_locked(struct rt_proc *p)
{
    return active_epoch && p && p->console_epoch == active_epoch &&
           __atomic_load_n(&p->console_waited, __ATOMIC_ACQUIRE);
}

bool rt_console_foreground(struct rt_proc *p)
{
    u64 d = rt_spin_lock(&rrx_lk);
    bool foreground = foreground_locked(p);

    rt_spin_unlock(&rrx_lk, d);
    return foreground;
}

bool rt_console_bind(struct rt_proc *p)
{
    u64 d = rt_spin_lock(&rrx_lk);

    if (active_epoch || console_generation == ~(u64)0) {
        rt_spin_unlock(&rrx_lk, d);
        return false;
    }
    p->console_epoch = active_epoch = ++console_generation;
    p->console_root = true;
    p->console_waited = true;
    p->console_status = RT_CONSOLE_NOEXEC;
    rt_spin_unlock(&rrx_lk, d);
    return true;
}

static bool may_read_locked(struct rt_proc *p)
{
    /* Only init and its explicitly waited legacy programs may read while
     * the managed session is down. Never admit a stale session child. */
    if (!active_epoch)
        return p && p->leader == rt_cur && !p->console_epoch &&
               (p->console_shell ||
                __atomic_load_n(&p->console_waited, __ATOMIC_ACQUIRE));
    if (rt_admin_rescue())
        return p && p->console_shell && p->leader == rt_cur;
    return foreground_locked(p) && p->leader == rt_cur;
}

void rt_uart_drain_isr(void)
{
    u64 d = rt_spin_lock(&rrx_lk);

    while (!(uart_read(UART_FR) & FR_RXFE)) {
        unsigned int h = rrx_h;
        unsigned int n = (h + 1u) % RRX_SIZE;
        char c = (char)uart_read(UART_DR);

        if (n != rrx_t) {
            rrx[h] = c;
            rrx_h = n;
        }
    }
    rt_spin_unlock(&rrx_lk, d);
}

/* Discard the cancelled line only through ETX. Leave later input queued. */
static bool take_ctrl_c_locked(void)
{
    unsigned int i = rrx_t;

    while (i != rrx_h) {
        char c = rrx[i];

        i = (i + 1u) % RRX_SIZE;
        if (c == 3) {
            rrx_t = i;
            return true;
        }
    }
    return false;
}

void rt_console_revoke(struct rt_proc *p)
{
    u64 d = rt_spin_lock(&rrx_lk);

    if (p->console_root && active_epoch == p->console_epoch) {
        active_epoch = 0;
        while (take_ctrl_c_locked())
            ;
    }
    rt_spin_unlock(&rrx_lk, d);
}

bool rt_take_ctrl_c(void)
{
    u64 d = rt_spin_lock(&rrx_lk);
    bool found = may_read_locked(rt_cur->proc) && take_ctrl_c_locked();

    rt_spin_unlock(&rrx_lk, d);
    return found;
}

int rt_getc_nb(void)
{
    u64 d = rt_spin_lock(&rrx_lk);
    unsigned int t = rrx_t;
    int c = -1;

    if (!may_read_locked(rt_cur->proc)) {
        c = -ES_EACCES;
    } else if (t != rrx_h) {
        c = (unsigned char)rrx[t];
        rrx_t = (t + 1u) % RRX_SIZE;
        if (rt_cur->proc->console_root)
            rt_cur->proc->console_status |= RT_CONSOLE_INTERACTED;
    }
    rt_spin_unlock(&rrx_lk, d);
    return c;
}

int rt_rx_pending(void)
{
    u64 d = rt_spin_lock(&rrx_lk);
    int pending = rrx_h != rrx_t;

    rt_spin_unlock(&rrx_lk, d);
    return pending;
}

static unsigned long puts_lk;

void rt_puts(const char *s)
{
    u64 d = rt_spin_lock(&puts_lk);

    puts_uart(s);
    rt_spin_unlock(&puts_lk, d);
}

void rt_puts_u64(const char *pfx, u64 v, const char *sfx)
{
    char digits[24];
    unsigned int i = sizeof(digits) - 1;

    digits[i] = '\0';
    do {
        digits[--i] = (char)('0' + (v % 10));
        v /= 10;
    } while (v);
    {
        char line[96];
        unsigned int n = 0, j;

        for (j = 0; pfx[j] && n < sizeof(line) - 1; j++)
            line[n++] = pfx[j];
        for (j = i; digits[j] && n < sizeof(line) - 1; j++)
            line[n++] = digits[j];
        for (j = 0; sfx[j] && n < sizeof(line) - 1; j++)
            line[n++] = sfx[j];
        line[n] = '\0';
        rt_puts(line);
    }
}

/* A panic may interrupt the lock holder. Write directly to the UART. */
void rt_puts_hex(const char *pfx, u64 v, const char *sfx)
{
    char line[64];
    unsigned int n = 0, j;
    static const char hex[] = "0123456789abcdef";
    int k;

    for (j = 0; pfx[j] && n < sizeof(line) - 1; j++)
        line[n++] = pfx[j];
    for (k = 60; k > 0; k -= 4)
        if ((v >> k) & 0xFu)
            break;
    for (; k >= 0 && n < sizeof(line) - 1; k -= 4)
        line[n++] = hex[(v >> k) & 0xFu];
    for (j = 0; sfx[j] && n < sizeof(line) - 1; j++)
        line[n++] = sfx[j];
    line[n] = '\0';
    puts_uart(line);
}

void rt_puts_n(const char *s, u32 len)
{
    u64 d = rt_spin_lock(&puts_lk);

    for (u32 i = 0; i < len; i++)
        uart_putc(s[i]);
    rt_spin_unlock(&puts_lk, d);
}
