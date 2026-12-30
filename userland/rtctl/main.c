/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include "rt-tool.h"
#include "rt-admin.h"

enum { NAME_MAX_LEN = 11, LOG_WORD_MAX = 15, FD_PATH_MAX = 47 };

static const struct {
    const char *name;
    unsigned op;
} queries[] = {
    { "ps", RT_U_PS }, { "hb", RT_U_HB }, { "health", RT_U_HEALTH },
    { "smpstat", RT_U_SMPSTAT }, { "fpstat", RT_U_FPSTAT },
    { "stackcheck", RT_U_STACKCHECK }, { "parts", RT_U_PARTS },
    { "calltrace", RT_U_CALLTRACE }, { "logmods", RT_U_LOGMODS },
    { "logdump", RT_U_LOGDUMP },
};

static int usage(int status)
{
    tool_puts("usage: rtctl <command> [args...]\n  ");
    for (unsigned i = 0; i < sizeof(queries) / sizeof(queries[0]); i++) {
        tool_puts(queries[i].name);
        tool_puts(" ");
    }
    tool_puts("yield sleep [1-9]\n  spawn <name> | gcore <path> | loglevel [module] <level>\n"
              "  logctrl [stat|flush|echo on|echo off]\n"
              "  ham add <name> <period-ticks> | ham ls | hambeat <name>\n"
              "  crashinfo | kdump | host | vm-exit | rescue\n");
    return status;
}

static int result(long rc)
{
    if (rc >= 0)
        return 0;
    tool_puts(rc == -ES_EPERM ? "rtctl: permission denied\n" :
              rc == -ES_EINVAL ? "rtctl: invalid argument\n" :
              rc == -ES_ENOENT ? "rtctl: not found\n" :
              rc == -ES_ENOMEM ? "rtctl: out of memory\n" : "rtctl: request failed\n");
    return 1;
}

static char *decimal(char *p, unsigned n)
{
    char digits[10];
    unsigned i = 0;

    do {
        digits[i++] = '0' + n % 10;
        n /= 10;
    } while (n);
    while (i)
        *p++ = digits[--i];
    return p;
}

/* Keep file access in the caller and close the descriptor on output failure. */
static int gcore(const char *path)
{
    static const char hex[] = "0123456789abcdef";
    unsigned char data[32];
    char line[112];
    unsigned offset = 0;
    /* sys_fdopen uses a 48-byte path buffer and truncates overlong names. */
    for (unsigned i = 0; path[i]; i++)
        if (i >= FD_PATH_MAX)
            return usage(2);
    long fd = tool_syscall(ES_NR_fdopen, (long)path, 0, 0);

    if (fd < 0) {
        tool_puts("gcore: open failed\n");
        return 1;
    }
    for (;;) {
        long n = tool_syscall(ES_NR_fdread, fd, (long)data, sizeof(data));

        if (n < 0) {
            tool_puts("gcore: read failed\n");
            break;
        }
        char *p = decimal(line, offset);
        if (n) {
            *p++ = ':';
            for (long i = 0; i < n; i++) {
                *p++ = ' ';
                *p++ = hex[data[i] >> 4];
                *p++ = hex[data[i] & 15];
            }
        }
        *p++ = '\n';
        *p = 0;
        if (tool_puts(n ? "gcore: " : "gcore: done ") || tool_puts(line))
            break;
        if (!n)
            return result(tool_syscall(ES_NR_fdclose, fd, 0, 0));
        offset += n;
    }
    tool_syscall(ES_NR_fdclose, fd, 0, 0);
    return 1;
}

/* The kernel accepts a single string. Reject ambiguous or truncated words. */
static int pack(char *out, int count, char **words, unsigned limit)
{
    for (int i = 0; i < count; i++) {
        const char *s = words[i];
        unsigned n = 0;

        if (!*s)
            return -1;
        if (i)
            *out++ = ' ';
        while (*s) {
            if (*s == ' ' || ++n > limit)
                return -1;
            *out++ = *s++;
        }
    }
    *out = 0;
    return 0;
}

static int valid_level(const char *s)
{
    return (*s >= '0' && *s <= '5' && !s[1]) || tool_streq(s, "off") ||
           tool_streq(s, "err") || tool_streq(s, "wrn") || tool_streq(s, "inf") ||
           tool_streq(s, "dbg") || tool_streq(s, "trc");
}

static int ham(int argc, char **argv)
{
    char name[NAME_MAX_LEN + 1];
    unsigned period = 0;

    if (argc == 3 && tool_streq(argv[2], "ls"))
        return tool_admin(RT_U_HAM_LS, NULL, 0);
    if (argc != 5 || !tool_streq(argv[2], "add") || pack(name, 1, argv + 3, NAME_MAX_LEN))
        return usage(2);
    if (tool_positive(argv[4], 0x7fffffffU, &period))
        return usage(2);
    return tool_admin(RT_U_HAM_ADD, name, period);
}

static int sleep_seconds(int argc, char **argv)
{
    unsigned seconds = 2;

    if (argc == 3 && argv[2][0] >= '1' && argv[2][0] <= '9' && !argv[2][1])
        seconds = argv[2][0] - '0';
    else if (argc != 2)
        return usage(2);
    tool_puts("sleeping...\n");
    long rc = tool_syscall(ES_NR_demo, RT_U_SLEEP, seconds, 0);
    if (rc == -ES_EINTR) {
        tool_puts("^C\n");
        return 130;
    }
    if (rc < 0)
        return result(rc);
    tool_puts("slept (rtos sleep)\n");
    return 0;
}

int main(int argc, char **argv)
{
    char args[2 * LOG_WORD_MAX + 2]; /* Two words of at most 15 bytes plus separator and NUL. */
    unsigned op;

    if (argc < 2)
        return usage(2);
    const char *name = argv[1];
    if (tool_streq(name, "ham"))
        return ham(argc, argv);
    if (tool_streq(name, "hambeat") && argc == 3 && !pack(args, 1, argv + 2, NAME_MAX_LEN))
        return tool_admin(RT_U_HAM_BEAT, args, 0);
    if (argc > 4)
        return usage(2);
    if (tool_streq(name, "sleep"))
        return sleep_seconds(argc, argv);
    if (argc == 2) {
        if (tool_streq(name, "help"))
            return usage(0);
        if (tool_streq(name, "host"))
            return tool_admin(RT_ADMIN_HOST, NULL, 0);
        if (tool_streq(name, "vm-exit"))
            return tool_admin(RT_ADMIN_EXIT, NULL, 0);
        if (tool_streq(name, "rescue"))
            return tool_admin(RT_ADMIN_RESCUE, NULL, 0);
        if (tool_streq(name, "crashinfo") || tool_streq(name, "kdump"))
            return tool_admin(RT_U_CRASHINFO, NULL, tool_streq(name, "kdump"));
        if (tool_streq(name, "yield")) {
            tool_puts("yielding...\n");
            long rc = tool_syscall(ES_NR_hvc, 1, 0, 0);
            if (!rc)
                tool_puts("resumed\n");
            return result(rc);
        }
        for (unsigned i = 0; i < sizeof(queries) / sizeof(queries[0]); i++)
            if (tool_streq(name, queries[i].name))
                return result(tool_syscall(ES_NR_demo, queries[i].op, 0, 0));
    }
    if (tool_streq(name, "gcore") && argc == 3 && *argv[2])
        return gcore(argv[2]);
    if (tool_streq(name, "spawn") && argc == 3)
        op = RT_U_SPAWN;
    else if (tool_streq(name, "loglevel") && argc >= 3 && valid_level(argv[argc - 1]))
        op = RT_U_LOGLEVEL;
    else if (tool_streq(name, "logctrl"))
        op = RT_U_LOGCTRL;
    else
        return usage(2);

    if (pack(args, argc - 2, argv + 2, op == RT_U_SPAWN ? NAME_MAX_LEN : LOG_WORD_MAX))
        return usage(2);
    if (op == RT_U_LOGCTRL && *args && !tool_streq(args, "stat") &&
        !tool_streq(args, "flush") && !tool_streq(args, "echo on") && !tool_streq(args, "echo off"))
        return usage(2);
    return result(tool_syscall(ES_NR_demo, op, (long)args, 0));
}
