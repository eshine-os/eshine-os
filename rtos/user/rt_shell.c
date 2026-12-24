/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "ux_common.h"

/* The linker places this translation unit in the EL0 image. */

#define EDIT_CAP 96
#include "console_edit.h"
#include "shell_core.h"

static struct console_edit editor;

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
    /* Console writes can complete only part of a long help message. */
    while (n) {
        long written = ux_sys3(ES_NR_write, 1, (long)s, (long)n);

        if (written <= 0)
            break;
        s += written;
        n -= written;
    }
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

static long wait_program(long pid)
{
    long st = 0;
    long waited;

    if (pid < 0) {
        ux_puts("run: fork failed err=");
        ux_put_dec((u64)(long)-pid);
        ux_puts("\n");
        return pid;
    }
    waited = ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    if (waited < 0) {
        ux_puts("run: wait failed err=");
        ux_put_dec((u64)-waited);
        ux_puts("\n");
        return waited;
    }
    ux_puts("run: exited code=");
    ux_put_dec((u64)st);
    ux_puts("\n");
    return st;
}

static long cmd_run_args(char *const *argv, int argc)
{
    init_drain();
    return wait_program(ux_spawn_exec(argv[0], argc, argv));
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

static void cmd_run(char *args)
{
    char *argv[UX_ARGC_MAX];
    int argc = ux_split(args, argv, UX_ARGC_MAX);

    if (argc <= 0) {
        ux_puts("run: usage: run <path> [args...]\n");
        return;
    }
    cmd_run_args(argv, argc);
}

static void ash_line(char *line)
{
    char *argv[] = { "/bin/busybox", "sh", "-c", line, NULL };
    long status = cmd_run_args(argv, 4);

    if (status == 127 && ux_streq(line, "selftest"))
        ux_puts("bsh: use the RTOS prompt for built-ins such as selftest\n");
}

static void cmd_bsh(char *args)
{
    char *argv[] = { "/bin/busybox", "sh", "-i", NULL };
    char *envp[] = { "PS1=ash> ", "PATH=/bin", "HOME=/", NULL };
    long pid;

    if (args && args[0]) {
        ash_line(args);
        return;
    }
    init_drain();
    ux_puts("bsh: Up/Down history, Tab completion, exit or Ctrl-D to return\n");
    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        long err = ux_sys3(ES_NR_execve, (long)argv[0], (long)argv, (long)envp);

        ux_puts("bsh: exec failed err=");
        ux_put_dec((u64)-err);
        ux_puts("\n");
        ux_sys1(ES_NR_exit, 126);
        return;
    }
    wait_program(pid);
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


static void cmd_svcdemo(void)
{
    ux_svc_govern(0);
}

/* Keep the old spellings for scripts, but list only the grouped names. */
struct shell_demo {
    const char *group;
    const char *name;
    const char *alias;
    void (*run)(void);
    u32 op;
};

#define USER_DEMO(group, name) { group, #name, #name "demo", cmd_##name##demo, 0 }
#define RT_DEMO(group, name, op) { group, #name, #name "demo", NULL, op }

static const struct shell_demo demos[] = {
    USER_DEMO("Process", fork),
    USER_DEMO("Process", exe),
    USER_DEMO("Process", pgid),
    USER_DEMO("Process", proc),
    USER_DEMO("Process", uname),
    USER_DEMO("Memory", mmap),
    USER_DEMO("Memory", mmapflags),
    USER_DEMO("Memory", shm),
    USER_DEMO("Memory", mprt),
    USER_DEMO("IPC", ipc),
    USER_DEMO("IPC", pulse),
    USER_DEMO("IPC", abort),
    USER_DEMO("IPC", long),
    { "IPC", "msgseg", "msgseg", cmd_msgsegdemo, 0 },
    USER_DEMO("IPC", mq),
    USER_DEMO("IPC", pipe),
    RT_DEMO("Sync", sem, RT_U_SEMDEMO),
    RT_DEMO("Sync", mutex, RT_U_MUTEXDEMO),
    RT_DEMO("Sync", pi, RT_U_PIDEMO),
    RT_DEMO("Sync", event, RT_U_EVENTDEMO),
    RT_DEMO("Sync", queue, RT_U_QUEUEDEMO),
    USER_DEMO("Sync", futex),
    USER_DEMO("Sync", futexpi),
    USER_DEMO("Sync", robust),
    USER_DEMO("CPU", sched),
    RT_DEMO("CPU", aps, RT_U_APS),
    RT_DEMO("CPU", smp, RT_U_SMPDEMO),
    RT_DEMO("CPU", ipi, RT_U_IPIDEMO),
    RT_DEMO("CPU", irq, RT_U_IRQDEMO),
    RT_DEMO("CPU", psci, RT_U_PSCIDEMO),
    RT_DEMO("CPU", stk, RT_U_STKDEMO),
    RT_DEMO("CPU", low, RT_U_LOWDEMO),
    USER_DEMO("Time", clock),
    USER_DEMO("Time", timer),
    USER_DEMO("Time", hrtimer),
    RT_DEMO("Time", tmo, RT_U_TMODEMO),
    RT_DEMO("Time", swt, RT_U_SWTDEMO),
    USER_DEMO("Signals", sig),
    { "Signals", "sig2", "sigdemo2", cmd_sigdemo2, 0 },
    USER_DEMO("Signals", sigq),
    USER_DEMO("Signals", siginfo),
    USER_DEMO("Files", fd),
    USER_DEMO("Files", wr),
    USER_DEMO("Files", ls),
    USER_DEMO("Files", fblk),
    USER_DEMO("Files", poll),
    USER_DEMO("Files", cloexec),
    USER_DEMO("Access", uid),
    USER_DEMO("Access", cap),
    { "Access", "cap2", "capdemo2", cmd_capdemo2, 0 },
    USER_DEMO("Access", rlimit),
    USER_DEMO("Access", rng),
    USER_DEMO("System", svc),
    USER_DEMO("System", slog),
    RT_DEMO("System", log, RT_U_LOGDEMO),
    RT_DEMO("System", dbg, RT_U_DBGDEMO),
    USER_DEMO("System", crash),
};

static const struct shell_table rt_table;

static const char *rt_candidate(const char *line, unsigned word, unsigned i)
{
    static const char *const topics[] = {
        "demo", "run", "bsh", "console", "log", "ham", "debug", "keys", NULL
    };
    static const char *const ham[] = { "add ", "ls", NULL };
    static const char *const logctl[] = { "flush", "stat", "echo on", "echo off", NULL };

    if (!word)
        return shell_candidate(&rt_table, i);
    if (word == 5 && ux_starts(line, "demo "))
        return i < sizeof(demos) / sizeof(demos[0]) ? demos[i].name : NULL;
    if (word == 5 && ux_starts(line, "help "))
        return topics[i];
    if (word == 4 && ux_starts(line, "ham "))
        return ham[i];
    if (word == 8 && ux_starts(line, "logctrl "))
        return logctl[i];
    return NULL;
}

static void list_demos(void)
{
    ux_puts("demo <name>  (e.g. demo fork, demo log 2)\n");
    for (u32 i = 0; i < sizeof(demos) / sizeof(demos[0]); i++) {
        const struct shell_demo *d = &demos[i];

        if (!i || !ux_streq(d->group, demos[i - 1].group)) {
            if (i)
                ux_puts("\n");
            ux_puts(d->group);
            ux_puts(":");
        }
        ux_puts(" ");
        ux_puts(d->name);
    }
    ux_puts("\n");
}

static bool run_demo(const char *line, bool grouped)
{
    for (u32 i = 0; i < sizeof(demos) / sizeof(demos[0]); i++) {
        const struct shell_demo *d = &demos[i];

        if (!ux_streq(line, grouped ? d->name : d->alias))
            continue;
        if (d->run)
            d->run();
        else
            ux_sys3(ES_NR_demo, d->op, 0, 0);
        return true;
    }
    if (ux_starts(line, grouped ? "log " : "logdemo ")) {
        const char *p = line + (grouped ? 4 : 8);
        u64 n = 0;

        while (*p >= '0' && *p <= '9' && n < 64)
            n = n * 10 + (u64)(*p++ - '0');
        if (n && !*p)
            ux_sys3(ES_NR_demo, RT_U_LOGDEMO, (long)n, 0);
        else
            ux_puts("usage: demo log [N]\n");
        return true;
    }
    return false;
}

static void shell_help(const char *topic)
{
    if (!*topic) {
        ux_puts("Tasks    ps  spawn <name>  sleep [1-9]  hb  yield\n"
                "Checks   selftest  utest  health  smpstat  fpstat  stackcheck\n"
                "Shell    echo <text>  run <path> [args...]  bsh [command]  host\n"
                "Demos    demo <name>  (type demo to list)\n"
                "Help     help demo | run | bsh | console | log | ham | debug | keys\n"
                "Keys     Up/Down recall history, Tab completes commands and topics.\n"
                "         Type help keys for cursor controls and Ctrl shortcuts.\n"
                "Console  Ctrl-^ (Ctrl-Shift-6), then 0/1/2 switches to a running VM.\n"
                "         Ctrl-] or Ctrl-^ then h returns to the hypervisor.\n");
    } else if (ux_streq(topic, "keys")) {
        ux_puts(edit_help);
        ux_puts("Ctrl+C stops sleep, selftest, logdump, demo log and foreground programs at interruptible calls.\n");
    } else if (ux_streq(topic, "demo")) {
        list_demos();
    } else if (ux_streq(topic, "run") || ux_streq(topic, "bsh")) {
        ux_puts("run <path> [args...]  Launch a program, e.g. run /bin/hello\n"
                "bsh [command]         Run one command or start interactive ash.\n"
                "Ctrl+C interrupts foreground applets.\n"
                "Up/Down recall commands, Tab completes names. exit or Ctrl-D returns to RTOS.\n");
    } else if (ux_streq(topic, "console")) {
        ux_puts("Ctrl-] or host returns to the hypervisor.\n"
                "Ctrl-^ then 0, 1 or 2 selects a running VM. Use h for host.\n"
                "At the hypervisor use vmstat and vmconsole <id>.\n");
    } else if (ux_streq(topic, "log")) {
        ux_puts("logmods  logdump  loglevel [module] <level>  demo log [N]\n"
                "logctrl [flush|stat|echo on|echo off]\n");
    } else if (ux_streq(topic, "ham")) {
        ux_puts("ham add <name> <period-ticks>  hambeat <name>  ham ls  hamprobe\n");
    } else if (ux_streq(topic, "debug")) {
        ux_puts("CPU      fp  fpdual  fpsmp  parts\n"
                "Checks   secprobe  atrandom  initrespawn  calltrace\n"
                "Crash    crashinfo  kdump  gcore <path>\n"
                "Disruptive: overflow  pscioff  pscireset  exit\n");
    } else {
        ux_puts("unknown help topic (try help)\n");
    }
}

static void rt_help(struct shell_call call)
{
    shell_help(*call.args ? call.args + 1 : call.args);
}

static void rt_demo(struct shell_call call)
{
    if (!*call.args)
        list_demos();
    else if (!run_demo(call.args + 1, true))
        ux_puts("unknown demo (type demo to list)\n");
}

static void rt_echo(struct shell_call call)
{
    ux_puts(call.args);
    ux_puts("\n");
}

static void rt_run(struct shell_call call)
{
    cmd_run(*call.args ? call.args + 1 : call.args);
}

static void rt_bsh(struct shell_call call)
{
    cmd_bsh(*call.args ? call.args + 1 : NULL);
}

static void rt_spawn(struct shell_call call)
{
    if (!*call.args)
        ux_puts("usage: spawn <name>\n");
    else
        ux_sys3(ES_NR_demo, RT_U_SPAWN, (long)(call.args + 1), 0);
}

static void rt_yield_cmd(struct shell_call call)
{
    (void)call;
    ux_puts("yielding...\n");
    ux_sys1(ES_NR_hvc, 1);
    ux_puts("resumed\n");
}

static void rt_sleep_cmd(struct shell_call call)
{
    const char *suffix = call.args;
    unsigned int secs = 2;

    if (suffix[0] == ' ' && suffix[1] >= '1' && suffix[1] <= '9'
        && suffix[2] == '\0')
        secs = (unsigned int)(suffix[1] - '0');
    else if (suffix[0] != '\0')
        secs = 0;
    if (secs == 0) {
        ux_puts("usage: sleep [1-9]\n");
    } else {
        ux_puts("sleeping...\n");
        if (ux_sys3(ES_NR_demo, RT_U_SLEEP, (long)secs, 0) == -ES_EINTR)
            ux_puts("^C\n");
        else
            ux_puts("slept (rtos sleep)\n");
    }
}

static void rt_unknown(const char *line)
{
    if (!run_demo(line, false))
        ux_puts("unknown command (try help)\n");
}

static void rt_ham(struct shell_call call)
{
    const char *p = call.args;
    char nm[12];
    u32 n = 0, per = 0;

    if (ux_streq(p, "ls")) {
        ux_sys2(ES_NR_demo, RT_U_HAM_LS, 0);
        return;
    }
    if (!ux_starts(p, "add ")) {
        ux_puts("unknown command (try help)\n");
        return;
    }
    p += 4;
    while (*p == ' ')
        p++;
    while (p[n] && p[n] != ' ' && n < sizeof(nm) - 1) {
        nm[n] = p[n];
        n++;
    }
    nm[n] = '\0';
    p += n;
    while (*p == ' ')
        p++;
    while (*p >= '0' && *p <= '9')
        per = per * 10 + (u32)(*p++ - '0');
    if (!n || !per) {
        ux_puts("usage: ham add <name> <period-ticks> | hambeat <name> | ham ls\n");
        return;
    }
    if (ux_sys3(ES_NR_demo, RT_U_HAM_ADD, (long)nm, (long)per))
        ux_puts("ham: add failed\n");
    else
        ux_puts("ham: added\n");
}

static void rt_hambeat(struct shell_call call)
{
    ux_puts(ux_sys3(ES_NR_demo, RT_U_HAM_BEAT, (long)call.args, 0)
             ? "ham: no such entity\n" : "ham: beat\n");
}

static void rt_loglevel(struct shell_call call)
{
    if (*call.args != ' ')
        ux_puts("usage: loglevel <lvl> | loglevel <mod> <lvl>\n");
    else
        ux_sys3(ES_NR_demo, RT_U_LOGLEVEL, (long)(call.args + 1), 0);
}

static void rt_logctrl(struct shell_call call)
{
    if (*call.args && *call.args != ' ')
        ux_puts("usage: logctrl [flush|stat|echo on|off]\n");
    else
        ux_sys3(ES_NR_demo, RT_U_LOGCTRL, (long)(*call.args ? call.args + 1 : ""), 0);
}

static void rt_gcore(struct shell_call call)
{
    cmd_gcore(call.args);
}

#define RT_SIMPLE(name, action)                 \
    static void rt_cmd_##name(struct shell_call call) \
    {                                           \
        (void)call;                             \
        action;                                 \
    }

RT_SIMPLE(host, ux_sys1(ES_NR_hvc, 2))
RT_SIMPLE(exit, ux_sys1(ES_NR_hvc, 3))
RT_SIMPLE(utest, cmd_utest())
RT_SIMPLE(secprobe, cmd_secprobe())
RT_SIMPLE(atrandom, cmd_atrandom())
RT_SIMPLE(initrespawn, cmd_initrespawn())
RT_SIMPLE(hamprobe, ux_svc_govern(1))
RT_SIMPLE(crashinfo, ux_sys2(ES_NR_demo, RT_U_CRASHINFO, 0))
RT_SIMPLE(kdump, ux_sys2(ES_NR_demo, RT_U_CRASHINFO, 1))
RT_SIMPLE(ps, ux_sys2(ES_NR_demo, RT_U_PS, 0))
RT_SIMPLE(hb, ux_sys2(ES_NR_demo, RT_U_HB, 0))
RT_SIMPLE(selftest, ux_sys2(ES_NR_demo, RT_U_SELFTEST, 0))
RT_SIMPLE(health, ux_sys2(ES_NR_demo, RT_U_HEALTH, 0))
RT_SIMPLE(smpstat, ux_sys2(ES_NR_demo, RT_U_SMPSTAT, 0))
RT_SIMPLE(fpstat, ux_sys2(ES_NR_demo, RT_U_FPSTAT, 0))
RT_SIMPLE(stackcheck, ux_sys2(ES_NR_demo, RT_U_STACKCHECK, 0))
RT_SIMPLE(fp, ux_sys2(ES_NR_demo, RT_U_FP, 0))
RT_SIMPLE(fpdual, ux_sys2(ES_NR_demo, RT_U_FPDUAL, 0))
RT_SIMPLE(fpsmp, ux_sys2(ES_NR_demo, RT_U_FPSMP, 0))
RT_SIMPLE(parts, ux_sys2(ES_NR_demo, RT_U_PARTS, 0))
RT_SIMPLE(calltrace, ux_sys2(ES_NR_demo, RT_U_CALLTRACE, 0))
RT_SIMPLE(overflow, ux_sys2(ES_NR_demo, RT_U_OVERFLOW, 0))
RT_SIMPLE(pscioff, ux_sys2(ES_NR_demo, RT_U_PSCIOFF, 0))
RT_SIMPLE(pscireset, ux_sys2(ES_NR_demo, RT_U_PSCIRESET, 0))
RT_SIMPLE(logmods, ux_sys2(ES_NR_demo, RT_U_LOGMODS, 0))
RT_SIMPLE(logdump, ux_sys2(ES_NR_demo, RT_U_LOGDUMP, 0))

#define SIMPLE(id) { .name = #id, .run = rt_cmd_##id, .syntax = SHELL_EXACT }
#define TAIL(id, fn, mode, hint) \
    { .name = id, .run = fn, .syntax = mode, .completion = hint }

/* Preserve the editor's candidate order and literal space rules. */
static const struct shell_command rt_commands[] = {
    TAIL("help", rt_help, SHELL_OPTIONAL, NULL),
    TAIL("demo", rt_demo, SHELL_OPTIONAL, NULL),
    TAIL("echo", rt_echo, SHELL_REQUIRED, "echo "),
    TAIL("run", rt_run, SHELL_OPTIONAL, "run "),
    TAIL("bsh", rt_bsh, SHELL_OPTIONAL, NULL),
    SIMPLE(host), SIMPLE(exit),
    TAIL("yield", rt_yield_cmd, SHELL_EXACT, NULL),
    SIMPLE(ps),
    TAIL("spawn", rt_spawn, SHELL_OPTIONAL, "spawn "),
    TAIL("sleep", rt_sleep_cmd, SHELL_PREFIX, "sleep "),
    SIMPLE(hb), SIMPLE(selftest), SIMPLE(utest), SIMPLE(health),
    SIMPLE(smpstat), SIMPLE(fpstat), SIMPLE(stackcheck),
    SIMPLE(fp), SIMPLE(fpdual), SIMPLE(fpsmp), SIMPLE(parts),
    SIMPLE(secprobe), SIMPLE(atrandom), SIMPLE(initrespawn),
    SIMPLE(calltrace), SIMPLE(crashinfo), SIMPLE(kdump),
    TAIL("gcore", rt_gcore, SHELL_REQUIRED, "gcore "),
    SIMPLE(overflow), SIMPLE(pscioff), SIMPLE(pscireset),
    TAIL("ham", rt_ham, SHELL_REQUIRED, "ham "),
    TAIL("hambeat", rt_hambeat, SHELL_REQUIRED, "hambeat "),
    SIMPLE(hamprobe),
    TAIL("loglevel", rt_loglevel, SHELL_PREFIX, NULL),
    SIMPLE(logmods), SIMPLE(logdump),
    TAIL("logctrl", rt_logctrl, SHELL_PREFIX, NULL),
};

static const struct shell_table rt_table = {
    rt_commands, sizeof(rt_commands) / sizeof(rt_commands[0]), NULL, rt_unknown,
};

static void shell_line(char *line)
{
    if (ux_streq(line, "?"))
        shell_help("");
    else
        shell_dispatch(&rt_table, line, EDIT_CAP, ux_puts);
}

char rt_shell_ustack[16384] __attribute__((aligned(16)));

void rt_shell_task(void *arg)
{
    (void)arg;
    edit_reset(&editor);
    init_inittab();
    ux_svc_govern(0);
    ux_puts("Type help for commands or demo to list demos. Ctrl-] returns to host.\n");
    for (;;) {
        char c, cmd[EDIT_CAP];

        ux_puts("rtos> ");
        for (;;) {
            if (ux_sys3(ES_NR_read, 0, (long)&c, 1) != 1 || (u8)c >= 0x80)
                continue;
            if (edit_key(&editor, c, "rtos> ", ux_puts, rt_candidate))
                break;
        }
        edit_copy(cmd, editor.line);
        edit_reset(&editor);
        shell_line(cmd);
        init_poll();
    }
}
