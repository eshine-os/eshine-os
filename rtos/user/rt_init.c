/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "ux_common.h"

#define INIT_RESPAWN_MAX 2
struct init_spawn {
    long pid;
    int argc;
    char arg[4][48];
};
static struct init_spawn init_resp[INIT_RESPAWN_MAX];
static int init_nresp;

/* Only init reaps asynchronous once jobs. Foreground jobs and explicit
 * respawn probes have a single synchronous waiter. */
static long once_pid[RT_PROC_MAX];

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
    if (pid <= 0 || pid > RT_PROC_MAX)
        return;
    if (wait) {
        ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
        return;
    }
    /* PIDs are slot indices in [1, RT_PROC_MAX]. */
    once_pid[pid - 1] = pid;
}

void init_poll(void)
{
    int i;

    for (unsigned j = 0; j < RT_PROC_MAX; j++) {
        long st;

        if (once_pid[j] && ux_sys3(ES_NR_wait4, once_pid[j], (long)&st, 1) == once_pid[j])
            once_pid[j] = 0;
    }

    for (i = 0; i < init_nresp; i++) {
        long st = 0;

        if (init_resp[i].pid <= 0)
            continue;
        if (ux_sys3(ES_NR_wait4, init_resp[i].pid, (long)&st, 1) ==
            init_resp[i].pid)
            init_resp[i].pid = 0;
    }
}

void cmd_initrespawn(void)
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
            if (ux_sys3(ES_NR_wait4, init_resp[i].pid, (long)&st, 0) == init_resp[i].pid)
                init_resp[i].pid = 0;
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
    char buf[193];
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

        if (n + 64 >= sizeof(buf))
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

/* Return only on an explicit failure. A normal session exit starts a new
 * shell. The kernel reports exec and fault outcomes independently of $?.
 */
static void supervise(void)
{
    unsigned failures = 0;

    for (;;) {
        long pid = ux_sys0(ES_NR_console_fork);
        u32 status = 0;

        if (pid == (long)RT_FORK_MAGIC) {
            char *argv[] = { "/bin/busybox", "sh", "-i", NULL };
            char *envp[] = { "PS1=ash> ", "PATH=/bin", "HOME=/", NULL };
            long rc = ux_sys3(ES_NR_execve, (long)argv[0], (long)argv, (long)envp);

            ux_puts("init: exec /bin/busybox failed errno=");
            ux_put_dec((u64)-rc);
            ux_puts("\n");
            ux_sys1(ES_NR_exit, 126);
            __builtin_unreachable();
        }
        if (pid < 0) {
            ux_puts("init: console fork failed errno=");
            ux_put_dec((u64)-pid);
            ux_puts("\n");
            return;
        }
        for (;;) {
            long child = ux_sys3(ES_NR_wait4, -1, (long)&status, 0);

            if (child == -ES_EINTR) {
                rt_admin_service();
                continue;
            }
            if (child == pid)
                break;
            if (child <= 0 || child > RT_PROC_MAX) {
                ux_puts("init: wait failed\n");
                return;
            }
            once_pid[child - 1] = 0;
        }
        if (status & RT_CONSOLE_NOEXEC)
            return;
        if (status & RT_CONSOLE_INTERACTED)
            failures = 0;
        if (status & RT_CONSOLE_ABNORMAL) {
            ux_puts("init: ash abnormal exit\n");
            if (++failures >= 2)
                return;
        } else {
            ux_puts("init: ash exited code=");
            ux_put_dec((status >> 8) & 255);
            ux_puts("\n");
        }
    }
}

/* PM binds descriptors 0..2 before the first user instruction. */
void rt_init_task(void *arg)
{
    (void)arg;
    init_inittab();
    ux_svc_govern(0);
    if (VM0_RECOVERY_IMAGE)
        ux_puts("init: minimal recovery image\n");
    else
        supervise();
    for (;;) {
        rt_rescue();
        supervise();
    }
}
