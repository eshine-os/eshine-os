/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "ux_common.h"

/* The linker places this translation unit in the EL0 image. */

#define RT_BUF_MAX 96

static char linebuf[RT_BUF_MAX];

int ux_streq(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

int ux_starts(const char *s, const char *pfx)
{
    while (*pfx) {
        if (*s++ != *pfx++)
            return 0;
    }
    return 1;
}

#define ES_CLOBBERS "x3", "x4", "x5", "x6", "x7", "x9", "x10", \
                    "x11", "x12", "x13", "x14", "x15", "x16",   \
                    "x17", "x18", "memory"

long ux_sys0(long nr)
{
    register long x0 __asm__("x0");
    register long x8 __asm__("x8") = nr;

    __asm__ volatile("svc #0" : "=r"(x0) : "r"(x8) : ES_CLOBBERS);
    return x0;
}

long ux_sys1(long nr, long a)
{
    register long x0 __asm__("x0") = a;
    register long x8 __asm__("x8") = nr;

    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8) : ES_CLOBBERS);
    return x0;
}

long ux_sys2(long nr, long a, long b)
{
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x8 __asm__("x8") = nr;

    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x1), "r"(x8) : ES_CLOBBERS);
    return x0;
}

long ux_sys3(long nr, long a, long b, long c)
{
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x2 __asm__("x2") = c;
    register long x3 __asm__("x3") = 0;
    register long x4 __asm__("x4") = 0;
    register long x5 __asm__("x5") = 0;
    register long x8 __asm__("x8") = nr;

    __asm__ volatile("svc #0" : "+r"(x0)
                     : "r"(x1), "r"(x2), "r"(x3), "r"(x4),
                       "r"(x5), "r"(x8)
                     : "x6", "x7", "x9", "x10", "x11", "x12",
                       "x13", "x14", "x15", "x16", "x17", "x18",
                       "memory");
    return x0;
}

long ux_sys4(long nr, long a, long b, long c, long d)
{
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x2 __asm__("x2") = c;
    register long x3 __asm__("x3") = d;
    register long x4 __asm__("x4") = 0;
    register long x5 __asm__("x5") = 0;
    register long x8 __asm__("x8") = nr;

    __asm__ volatile("svc #0" : "+r"(x0)
                     : "r"(x1), "r"(x2), "r"(x3), "r"(x4),
                       "r"(x5), "r"(x8)
                     : "x6", "x7", "x9", "x10", "x11", "x12",
                       "x13", "x14", "x15", "x16", "x17", "x18",
                       "memory");
    return x0;
}

long ux_sys6(long nr, long a, long b, long c, long d, long e, long f)
{
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x2 __asm__("x2") = c;
    register long x3 __asm__("x3") = d;
    register long x4 __asm__("x4") = e;
    register long x5 __asm__("x5") = f;
    register long x8 __asm__("x8") = nr;

    __asm__ volatile("svc #0" : "+r"(x0)
                     : "r"(x1), "r"(x2), "r"(x3), "r"(x4),
                       "r"(x5), "r"(x8)
                     : "x6", "x7", "x9", "x10", "x11", "x12",
                       "x13", "x14", "x15", "x16", "x17", "x18",
                       "memory");
    return x0;
}

void ux_puts(const char *s)
{
    unsigned long n = 0;

    while (s[n])
        n++;
    ux_sys3(ES_NR_write, 1, (long)s, (long)n);
}

void ux_put_dec(u64 v)
{
    char digits[24];
    unsigned int i = sizeof(digits) - 1;
    unsigned int n = 0, j;

    digits[i] = '\0';
    do {
        digits[--i] = (char)('0' + (v % 10));
        v /= 10;
    } while (v);
    for (j = i; digits[j] && n < sizeof(digits) - 1; j++)
        digits[n++] = digits[j];
    digits[n] = '\0';
    ux_puts(digits + i);
}

static const char hexdig[] = "0123456789abcdef";

void ux_put_hex2(u8 v)
{
    char c[2];

    c[0] = hexdig[v >> 4];
    c[1] = hexdig[v & 15];
    ux_sys3(ES_NR_write, 1, (long)c, 2);
}


int ux_split(char *args, char **argv, u32 max)
{
    int argc = 0;

    while (*args == ' ')
        args++;
    while (*args && (u32)argc < max) {
        argv[argc++] = args;
        while (*args && *args != ' ')
            args++;
        if (*args)
            *args++ = '\0';
        while (*args == ' ')
            args++;
    }
    return argc;
}


#define INIT_RESPAWN_MAX 2
struct init_spawn {
    long pid;
    int argc;
    char arg[4][48];
};
static struct init_spawn init_resp[INIT_RESPAWN_MAX];
static int init_nresp;

/*
 * Serialize loads so respawn and interactive commands cannot interleave ramfs
 * transfers.
 */
static void init_drain(void)
{
    int i;

    for (i = 0; i < init_nresp; i++) {
        long st = 0;

        if (init_resp[i].pid <= 0)
            continue;
        ux_sys3(ES_NR_wait4, init_resp[i].pid, (long)&st, 0);
        init_resp[i].pid = 0;
    }
}

static void cmd_run_args(char *const *argv, int argc)
{
    long st = 0;
    long pid;

    init_drain();
    pid = ux_spawn_exec(argv[0], argc, argv);

    if (pid < 0) {
        ux_puts("run: fork failed err=");
        ux_put_dec((u64)(long)-pid);
        ux_puts("\n");
        return;
    }
    ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    ux_puts("run: exited code=");
    ux_put_dec((u64)st);
    ux_puts("\n");
}

static void init_run(char *proc, int wait, int track)
{
    char *argv[4];
    int argc = ux_split(proc, argv, 4);
    long pid, st = 0;

    if (argc <= 0)
        return;
    if (track) {
        if (init_nresp < INIT_RESPAWN_MAX) {
            struct init_spawn *sp = &init_resp[init_nresp++];
            int a, b;

            sp->pid = 0;
            sp->argc = argc;
            for (a = 0; a < argc && a < 4; a++)
                for (b = 0; b < 47 && argv[a][b]; b++)
                    sp->arg[a][b] = argv[a][b], sp->arg[a][b + 1] = '\0';
        }
        return;
    }
    pid = ux_spawn_exec(argv[0], argc, argv);
    if (pid < 0)
        return;
    if (wait) {
        ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
        return;
    }
}

static u64 sleep_ts[2];
static const u32 sleep_gate;

void ux_sleep_ticks(u32 ticks)
{
    sleep_ts[0] = 0;
    sleep_ts[1] = (u64)ticks * 10 * 1000 * 1000;
    ux_sys4(ES_NR_futex, (long)&sleep_gate, RT_FUTEX_WAIT, 0,
         (long)sleep_ts);
}

static void init_poll(void)
{
    int i;

    for (i = 0; i < init_nresp; i++) {
        long st = 0;

        if (init_resp[i].pid <= 0)
            continue;
        if (ux_sys3(ES_NR_wait4, init_resp[i].pid, (long)&st, 1) ==
            init_resp[i].pid)
            init_resp[i].pid = 0;
    }
}

static void cmd_initrespawn(void)
{
    int i;

    for (i = 0; i < init_nresp; i++) {
        long st = 0;
        char *argv[4];
        int a;

        for (a = 0; a < 4; a++)
            argv[a] = init_resp[i].arg[a];
        ux_puts("init: respawn ");
        ux_puts(init_resp[i].arg[0]);
        ux_puts("\n");
        init_resp[i].pid = ux_spawn_exec(argv[0], init_resp[i].argc, argv);
        if (init_resp[i].pid > 0) {
            ux_sys3(ES_NR_wait4, init_resp[i].pid, (long)&st, 0);
            ux_puts("init: exited code=");
            ux_put_dec((u64)(u32)st);
            ux_puts("\n");
        }
        else
            init_resp[i].pid = 0;
    }
}

static void init_inittab(void)
{
    char buf[192];
    long fd;
    u32 n = 0, tries = 0;

    while (tries++ < 200) {
        fd = ux_sys1(ES_NR_fdopen, (long)"/etc/inittab");
        if (fd >= 0)
            break;
        ux_sleep_ticks(1);
    }
    if (fd < 0) {
        ux_puts("init: no /etc/inittab\n");
        return;
    }
    for (;;) {
        long r;

        if (n + 64 > sizeof(buf))
            break;
        r = ux_sys3(ES_NR_fdread, fd, (long)(buf + n), 64);
        if (r <= 0)
            break;
        n += (u32)r;
    }
    ux_sys1(ES_NR_fdclose, fd);
    buf[n] = '\0';
    {
        char *line = buf;

        while (line < buf + n) {
            char *nl = line, *f[4];
            int fi = 0, wait = 0, track = 0;

            while (*nl && *nl != '\n')
                nl++;
            if (*nl)
                *nl++ = '\0';
            if (*line != '#') {
                char *p = line;

                f[0] = f[1] = f[2] = f[3] = 0;
                while (*p && fi < 4) {
                    f[fi++] = p;
                    while (*p && *p != ':')
                        p++;
                    if (*p)
                        *p++ = '\0';
                }
                if (fi == 4 && f[2] && f[3]) {
                    if (ux_streq(f[2], "sysinit") || ux_streq(f[2], "wait"))
                        wait = 1;
                    else if (ux_streq(f[2], "respawn"))
                        track = 1;
                    else if (!ux_streq(f[2], "once"))
                        goto next;
                    init_run(f[3], wait, track);
                    ux_puts("init: ");
                    ux_puts(f[2]);
                    ux_puts(" ");
                    ux_puts(f[3]);
                    ux_puts("\n");
                }
            }
next:
            line = nl;
        }
    }
    ux_puts("init: inittab processed\n");
}

static void cmd_run(const char *args)
{
    char *argv[UX_ARGC_MAX];
    int argc = ux_split((char *)args, argv, UX_ARGC_MAX);

    if (argc <= 0) {
        ux_puts("run: usage: run <path> [args...]\n");
        return;
    }
    cmd_run_args((char *const *)argv, argc);
}

static void cmd_bsh(const char *args)
{
    char line[80];
    char *argv[5];

    if (args && args[0]) {
        argv[0] = (char *)"/bin/busybox";
        argv[1] = (char *)"sh";
        argv[2] = (char *)"-c";
        argv[3] = (char *)args;
        argv[4] = NULL;
        cmd_run_args(argv, 4);
        return;
    }
    ux_puts("bsh: busybox ash line REPL (empty line = exit)\n");
    for (;;) {
        char c;
        unsigned int idx = 0;

        ux_puts("ash> ");
        for (;;) {
            if (ux_sys3(ES_NR_read, 0, (long)&c, 1) != 1)
                continue;
            if (c == '\r' || c == '\n') {
                ux_sys3(ES_NR_write, 1, (long)"\n", 1);
                break;
            }
            if ((c == 0x7f || c == '\b') && idx > 0) {
                idx--;
                ux_sys3(ES_NR_write, 1, (long)"\b \b", 3);
                continue;
            }
            if (idx < sizeof(line) - 1 && c >= 0x20 && c < 0x7f) {
                line[idx++] = c;
                ux_sys3(ES_NR_write, 1, (long)&c, 1);
            }
        }
        line[idx] = '\0';
        if (!line[0])
            break;
        argv[0] = (char *)"/bin/busybox";
        argv[1] = (char *)"sh";
        argv[2] = (char *)"-c";
        argv[3] = line;
        argv[4] = NULL;
        cmd_run_args(argv, 4);
    }
    ux_puts("bsh: exit REPL\n");
}

void ux_fd_dump(const char *path, const char *tag)
{
    long fd, n, total = 0;
    char buf[64];

    fd = ux_sys1(ES_NR_fdopen, (long)path);
    if (fd < 0) {
        ux_puts("fddemo: open ");
        ux_puts(path);
        ux_puts(" failed\n");
        return;
    }
    for (;;) {
        n = ux_sys3(ES_NR_fdread, fd, (long)buf, sizeof(buf));
        if (n <= 0)
            break;
        ux_sys3(ES_NR_write, 1, (long)buf, (long)n);
        total += n;
    }
    ux_sys1(ES_NR_fdclose, fd);
    ux_puts(tag);
    ux_put_dec((u64)total);
    ux_puts(" bytes\n");
}

static void cmd_gcore(const char *path)
{
    char buf[32];
    long fd, n;
    u32 off = 0, i;

    if (!path || !path[0]) {
        ux_puts("gcore: usage: gcore <path>\n");
        return;
    }
    fd = ux_sys1(ES_NR_fdopen, (long)path);
    if (fd < 0) {
        ux_puts("gcore: open failed\n");
        return;
    }
    for (;;) {
        n = ux_sys3(ES_NR_fdread, fd, (long)buf, sizeof(buf));
        if (n <= 0)
            break;
        ux_puts("gcore: ");
        ux_put_dec((u64)off);
        ux_puts(":");
        for (i = 0; i < (u32)n; i++) {
            ux_puts(" ");
            ux_put_hex2((u8)buf[i]);
        }
        ux_puts("\n");
        off += (u32)n;
    }
    ux_sys1(ES_NR_fdclose, fd);
    ux_puts("gcore: done ");
    ux_put_dec((u64)off);
    ux_puts(" bytes\n");
}


static void shell_line(char *line)
{
    if (ux_streq(line, "exit")) {
        ux_sys1(ES_NR_hvc, 3);
    } else if (ux_streq(line, "yield")) {
        ux_puts("yielding...\n");
        ux_sys1(ES_NR_hvc, 1);
        ux_puts("resumed\n");
    } else if (ux_streq(line, "selftest")) {
        ux_sys2(ES_NR_demo, RT_U_SELFTEST, 0);
    } else if (ux_streq(line, "ps")) {
        ux_sys2(ES_NR_demo, RT_U_PS, 0);
    } else if (ux_streq(line, "fp")) {
        ux_sys2(ES_NR_demo, RT_U_FP, 0);
    } else if (ux_streq(line, "semdemo")) {
        ux_sys2(ES_NR_demo, RT_U_SEMDEMO, 0);
    } else if (ux_streq(line, "mutexdemo")) {
        ux_sys2(ES_NR_demo, RT_U_MUTEXDEMO, 0);
    } else if (ux_streq(line, "pidemo")) {
        ux_sys2(ES_NR_demo, RT_U_PIDEMO, 0);
    } else if (ux_streq(line, "fpdual")) {
        ux_sys2(ES_NR_demo, RT_U_FPDUAL, 0);
    } else if (ux_streq(line, "eventdemo")) {
        ux_sys2(ES_NR_demo, RT_U_EVENTDEMO, 0);
    } else if (ux_streq(line, "queuedemo")) {
        ux_sys2(ES_NR_demo, RT_U_QUEUEDEMO, 0);
    } else if (ux_streq(line, "smpdemo")) {
        ux_sys2(ES_NR_demo, RT_U_SMPDEMO, 0);
    } else if (ux_streq(line, "smpstat")) {
        ux_sys2(ES_NR_demo, RT_U_SMPSTAT, 0);
    } else if (ux_streq(line, "ipidemo")) {
        ux_sys2(ES_NR_demo, RT_U_IPIDEMO, 0);
    } else if (ux_streq(line, "fpsmp")) {
        ux_sys2(ES_NR_demo, RT_U_FPSMP, 0);
    } else if (ux_streq(line, "tmodemo")) {
        ux_sys2(ES_NR_demo, RT_U_TMODEMO, 0);
    } else if (ux_streq(line, "swtdemo")) {
        ux_sys2(ES_NR_demo, RT_U_SWTDEMO, 0);
    } else if (ux_streq(line, "irqdemo")) {
        ux_sys2(ES_NR_demo, RT_U_IRQDEMO, 0);
    } else if (ux_streq(line, "lowdemo")) {
        ux_sys2(ES_NR_demo, RT_U_LOWDEMO, 0);
    } else if (ux_streq(line, "stkdemo")) {
        ux_sys2(ES_NR_demo, RT_U_STKDEMO, 0);
    } else if (ux_streq(line, "stackcheck")) {
        ux_sys2(ES_NR_demo, RT_U_STACKCHECK, 0);
    } else if (ux_streq(line, "overflow")) {
        ux_sys2(ES_NR_demo, RT_U_OVERFLOW, 0);
    } else if (ux_streq(line, "fpstat")) {
        ux_sys2(ES_NR_demo, RT_U_FPSTAT, 0);
    } else if (ux_streq(line, "hb")) {
        ux_sys2(ES_NR_demo, RT_U_HB, 0);
    } else if (ux_streq(line, "utest")) {
        cmd_utest();
    } else if (ux_streq(line, "forkdemo")) {
        cmd_forkdemo();
    } else if (ux_streq(line, "mmapdemo")) {
        cmd_mmapdemo();
    } else if (ux_streq(line, "secprobe")) {
        cmd_secprobe();
    } else if (ux_streq(line, "exedemo")) {
        cmd_exedemo();
    } else if (ux_streq(line, "ipcdemo")) {
        cmd_ipcdemo();
    } else if (ux_streq(line, "pulsedemo")) {
        cmd_pulsedemo();
    } else if (ux_streq(line, "abortdemo")) {
        cmd_abortdemo();
    } else if (ux_streq(line, "fddemo")) {
        cmd_fddemo();
    } else if (ux_starts(line, "run ")) {
        cmd_run(line + 4);
    } else if (ux_streq(line, "bsh")) {
        cmd_bsh(NULL);
    } else if (ux_starts(line, "bsh ")) {
        cmd_bsh(line + 4);
    } else if (ux_streq(line, "atrandom")) {
        cmd_atrandom();
    } else if (ux_streq(line, "rngdemo")) {
        cmd_rngdemo();
    } else if (ux_streq(line, "clockdemo")) {
        cmd_clockdemo();
    } else if (ux_streq(line, "hrtimerdemo")) {
        cmd_hrtimerdemo();
    } else if (ux_streq(line, "procdemo")) {
        cmd_procdemo();
    } else if (ux_streq(line, "slogdemo")) {
        cmd_slogdemo();
    } else if (ux_streq(line, "initrespawn")) {
        cmd_initrespawn();
    } else if (ux_streq(line, "capdemo")) {
        cmd_capdemo();
    } else if (ux_streq(line, "capdemo2")) {
        cmd_capdemo2();
    } else if (ux_streq(line, "rlimitdemo")) {
        cmd_rlimitdemo();
    } else if (ux_streq(line, "uiddemo")) {
        cmd_uiddemo();
    } else if (ux_streq(line, "scheddemo")) {
        cmd_scheddemo();
    } else if (ux_streq(line, "sigdemo2")) {
        cmd_sigdemo2();
    } else if (ux_streq(line, "siginfodemo")) {
        cmd_siginfodemo();
    } else if (ux_streq(line, "timerdemo")) {
        cmd_timerdemo();
    } else if (ux_streq(line, "robustdemo")) {
        cmd_robustdemo();
    } else if (ux_streq(line, "pgiddemo")) {
        cmd_pgiddemo();
    } else if (ux_streq(line, "cloexecdemo")) {
        cmd_cloexecdemo();
    } else if (ux_streq(line, "unamedemo")) {
        cmd_unamedemo();
    } else if (ux_streq(line, "polldemo")) {
        cmd_polldemo();
    } else if (ux_streq(line, "calltrace")) {
        ux_sys2(ES_NR_demo, RT_U_CALLTRACE, 0);
    } else if (ux_streq(line, "apsdemo")) {
        ux_sys2(ES_NR_demo, RT_U_APS, 0);
    } else if (ux_streq(line, "mprtdemo")) {
        cmd_mprtdemo();
    } else if (ux_streq(line, "parts")) {
        ux_sys2(ES_NR_demo, RT_U_PARTS, 0);
    } else if (ux_starts(line, "ham add ")) {
        const char *p = line + 8;
        char nm[12];
        u32 n = 0, per = 0;

        while (*p == ' ')
            p++;
        while (p[n] && p[n] != ' ' && n < sizeof(nm) - 1)
            n++;
        if (!n)
            goto ham_usage;
        {
            u32 i;

            for (i = 0; i < n; i++)
                nm[i] = p[i];
            nm[n] = '\0';
        }
        p += n;
        while (*p == ' ')
            p++;
        while (*p >= '0' && *p <= '9')
            per = per * 10 + (u32)(*p++ - '0');
        if (!per) {
ham_usage:
            ux_puts("usage: ham add <name> <period-ticks> | hambeat <name> | ham ls\n");
            return;
        }
        {
            long r = ux_sys3(ES_NR_demo, RT_U_HAM_ADD, (long)nm, (long)per);

            if (r)
                ux_puts("ham: add failed\n");
            else
                ux_puts("ham: added\n");
        }
    } else if (ux_starts(line, "hambeat ")) {
        ux_puts(ux_sys3(ES_NR_demo, RT_U_HAM_BEAT, (long)(line + 8), 0)
                 ? "ham: no such entity\n" : "ham: beat\n");
    } else if (ux_streq(line, "ham ls")) {
        ux_sys2(ES_NR_demo, RT_U_HAM_LS, 0);
    } else if (ux_streq(line, "pscidemo")) {
        ux_sys2(ES_NR_demo, RT_U_PSCIDEMO, 0);
    } else if (ux_streq(line, "pscioff")) {
        ux_sys2(ES_NR_demo, RT_U_PSCIOFF, 0);
    } else if (ux_streq(line, "pscireset")) {
        ux_sys2(ES_NR_demo, RT_U_PSCIRESET, 0);
    } else if (ux_streq(line, "dbgdemo")) {
        ux_sys2(ES_NR_demo, RT_U_DBGDEMO, 0);
    } else if (ux_streq(line, "hamprobe")) {
        ux_svc_govern(1);
    } else if (ux_streq(line, "svcdemo")) {
        ux_svc_govern(0);
    } else if (ux_streq(line, "health")) {
        ux_sys2(ES_NR_demo, RT_U_HEALTH, 0);
    } else if (ux_streq(line, "logdemo")) {
        ux_sys3(ES_NR_demo, RT_U_LOGDEMO, 0, 0);
    } else if (ux_starts(line, "logdemo ")) {
        u64 n = 0;
        u32 i = 8;

        while (line[i] >= '0' && line[i] <= '9' && n < 64)
            n = n * 10 + (u64)(line[i++] - '0');
        if (n && (line[i] == '\0'))
            ux_sys3(ES_NR_demo, RT_U_LOGDEMO, (long)n, 0);
        else
            ux_puts("usage: logdemo [N]\n");
    } else if (ux_starts(line, "loglevel")) {
        if (line[8] != ' ')
            ux_puts("usage: loglevel <lvl> | loglevel <mod> <lvl>\n");
        else
            ux_sys3(ES_NR_demo, RT_U_LOGLEVEL, (long)(line + 9), 0);
    } else if (ux_streq(line, "logmods")) {
        ux_sys2(ES_NR_demo, RT_U_LOGMODS, 0);
    } else if (ux_streq(line, "logdump")) {
        ux_sys2(ES_NR_demo, RT_U_LOGDUMP, 0);
    } else if (ux_starts(line, "logctrl")) {
        if (line[7] == '\0')
            ux_sys3(ES_NR_demo, RT_U_LOGCTRL, (long)"", 0);
        else if (line[7] == ' ')
            ux_sys3(ES_NR_demo, RT_U_LOGCTRL, (long)(line + 8), 0);
        else
            ux_puts("usage: logctrl [flush|stat|echo on|off]\n");
    } else if (ux_streq(line, "crashdemo")) {
        cmd_crashdemo();
    } else if (ux_streq(line, "kdump")) {
        ux_sys2(ES_NR_demo, RT_U_CRASHINFO, 1);
    } else if (ux_streq(line, "crashinfo")) {
        ux_sys2(ES_NR_demo, RT_U_CRASHINFO, 0);
    } else if (ux_starts(line, "gcore ")) {
        cmd_gcore(line + 6);
    } else if (ux_streq(line, "futexdemo")) {
        cmd_futexdemo();
    } else if (ux_streq(line, "mmapflagsdemo")) {
        cmd_mmapflagsdemo();
    } else if (ux_streq(line, "futexpidemo")) {
        cmd_futexpidemo();
    } else if (ux_streq(line, "sigdemo")) {
        cmd_sigdemo();
    } else if (ux_streq(line, "shmdemo")) {
        cmd_shmdemo();
    } else if (ux_streq(line, "msgseg")) {
        cmd_msgsegdemo();
    } else if (ux_streq(line, "mqdemo")) {
        cmd_mqdemo();
    } else if (ux_streq(line, "pipedemo")) {
        cmd_pipedemo();
    } else if (ux_streq(line, "longdemo")) {
        cmd_longdemo();
    } else if (ux_streq(line, "sigqdemo")) {
        cmd_sigqdemo();
    } else if (ux_streq(line, "wrdemo")) {
        cmd_wrdemo();
    } else if (ux_streq(line, "lsdemo")) {
        cmd_lsdemo();
    } else if (ux_streq(line, "fblkdemo")) {
        cmd_fblkdemo();
    } else if (ux_starts(line, "spawn ")) {
        ux_sys3(ES_NR_demo, RT_U_SPAWN, (long)(line + 6), 0);
    } else if (ux_starts(line, "sleep")) {
        unsigned int secs = 2;

        if (line[5] == ' ' && line[6] >= '1' && line[6] <= '9'
            && line[7] == '\0')
            secs = (unsigned int)(line[6] - '0');
        else if (line[5] != '\0')
            secs = 0;
        if (secs == 0) {
            ux_puts("usage: sleep [1-9]\n");
        } else {
            ux_puts("sleeping...\n");
            ux_sys3(ES_NR_demo, RT_U_SLEEP, (long)secs, 0);
            ux_puts("slept (rtos sleep)\n");
        }
    } else if (ux_streq(line, "host")) {
        ux_puts("releasing console...\n");
        ux_sys1(ES_NR_hvc, 2);
    } else if (ux_starts(line, "echo ")) {
        ux_puts(line + 5);
        ux_puts("\n");
    } else if (line[0]) {
        ux_puts("rtos: try echo <t> | selftest | utest | ps | spawn <n> | sleep [1-9]"
                 " | forkdemo | mmapdemo | exedemo | ipcdemo | pulsedemo | abortdemo | fddemo"
                 " | futexdemo | sigdemo | sigqdemo | siginfodemo | wrdemo | lsdemo | fblkdemo | shmdemo | msgseg | mqdemo | pipedemo | longdemo | run <p>"
                 " | fp | fpdual | fpstat | hb | yield | semdemo | mutexdemo"
                 " | pidemo | eventdemo | queuedemo | smpdemo | ipidemo | fpsmp | tmodemo | swtdemo | irqdemo | lowdemo"
                 " | stkdemo | stackcheck | overflow | host | exit\n");
    }
}

char rt_shell_ustack[16384] __attribute__((aligned(16)));

void rt_shell_task(void *arg)
{
    unsigned int idx = 0;

    (void)arg;
    init_inittab();
    ux_svc_govern(0);
    ux_puts("rtos> ");
    for (;;) {
        char c;

        if (ux_sys3(ES_NR_read, 0, (long)&c, 1) != 1)
            continue;
        if (c == '\r' || c == '\n') {
            ux_sys3(ES_NR_write, 1, (long)"\n", 1);
            linebuf[idx] = '\0';
            shell_line(linebuf);
            init_poll();
            idx = 0;
            ux_puts("rtos> ");
        } else if ((c == 0x7f || c == '\b') && idx > 0) {
            idx--;
            ux_sys3(ES_NR_write, 1, (long)"\b \b", 3);
        } else if (idx < RT_BUF_MAX - 1 && c >= 0x20 && c < 0x7f) {
            linebuf[idx++] = c;
            ux_sys3(ES_NR_write, 1, (long)&c, 1);
        }
    }
}
