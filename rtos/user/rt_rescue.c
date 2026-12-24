/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "ux_common.h"
#include "shell_core.h"
#define EDIT_CAP 96
#include "console_edit.h"

static struct console_edit editor;
static bool retry;
static const struct shell_table recovery;

static void help(struct shell_call call)
{
    static const char *const labels[] = { "  Recovery:" };

    if (!*call.args) {
        ux_puts("Rescue commands");
        shell_list(&recovery, labels, ux_puts);
        ux_puts("\n  Keys     Up/Down recall history, Tab completes commands.\n"
                "  Console  Ctrl-] returns to the hypervisor.\n");
    } else if (ux_streq(call.args, " keys")) {
        ux_puts(edit_help);
    } else {
        ux_puts("unknown help topic (try help)\n");
    }
}

static void echo(struct shell_call call)
{
    ux_puts(call.args);
    ux_puts("\n");
}

static void check_files(void)
{
    static const char *const paths[] = { "/bin/busybox", "/bin/rtctl", "/etc/inittab" };

    for (unsigned i = 0; i < sizeof(paths) / sizeof(*paths); i++) {
        long fd = ux_sys1(ES_NR_fdopen, (long)paths[i]);

        ux_puts(paths[i]);
        ux_puts(fd < 0 ? " missing\n" : " present\n");
        if (fd >= 0)
            ux_sys1(ES_NR_fdclose, fd);
    }
}

/* The minimal image can check its shipped ELF without a general launcher. */
static void hello(void)
{
    char *argv[] = { "/bin/hello", NULL };
    long pid = ux_spawn_exec(argv[0], 1, argv);
    long status = 0;

    if (pid <= 0 || ux_sys3(ES_NR_wait4, pid, (long)&status, 0) != pid) {
        ux_puts("hello: launch or wait failed\n");
        return;
    }
    ux_puts("run: exited code=");
    ux_put_dec((u64)status);
    ux_puts("\n");
}

#define ACTION(name, action) \
    static void do_##name(struct shell_call call) { (void)call; action; }

ACTION(ps, ux_sys2(ES_NR_demo, RT_U_PS, 0))
ACTION(health, ux_sys2(ES_NR_demo, RT_U_HEALTH, 0))
ACTION(smpstat, ux_sys2(ES_NR_demo, RT_U_SMPSTAT, 0))
ACTION(stackcheck, ux_sys2(ES_NR_demo, RT_U_STACKCHECK, 0))
ACTION(logdump, ux_sys2(ES_NR_demo, RT_U_LOGDUMP, 0))
ACTION(crashinfo, ux_sys2(ES_NR_demo, RT_U_CRASHINFO, 0))
ACTION(ramfs, check_files())
ACTION(hello, hello())
ACTION(retry, retry = true)
ACTION(host, ux_sys1(ES_NR_hvc, 2))

#define ENTRY(id) { .name = #id, .run = do_##id, .syntax = SHELL_EXACT }
static const struct shell_command commands[] = {
    { .name = "help", .run = help, .syntax = SHELL_OPTIONAL },
    { .name = "echo", .run = echo, .syntax = SHELL_REQUIRED, .completion = "echo " },
    ENTRY(ps), ENTRY(health), ENTRY(smpstat), ENTRY(stackcheck), ENTRY(logdump),
    ENTRY(crashinfo), ENTRY(ramfs), ENTRY(retry), ENTRY(host), ENTRY(hello),
};

static void unknown(const char *line)
{
    (void)line;
    ux_puts("unknown command (try help)\n");
}

static const struct shell_table recovery = {
    commands, sizeof(commands) / sizeof(*commands), NULL, unknown,
};

static const char *candidate(const char *line, unsigned word, unsigned i)
{
    if (!word)
        return shell_candidate(&recovery, i);
    return word == 5 && ux_starts(line, "help ") && !i ? "keys" : NULL;
}

void rt_rescue(void)
{
    retry = false;
    edit_reset(&editor);
    ux_puts("init: entering rescue shell\n");
    while (!retry) {
        char c, line[EDIT_CAP];

        ux_puts("rescue> ");
        do {
            if (ux_sys3(ES_NR_read, 0, (long)&c, 1) != 1 || (u8)c >= 0x80)
                continue;
            if (edit_key(&editor, c, "rescue> ", ux_puts, candidate))
                break;
        } while (true);
        edit_copy(line, editor.line);
        edit_reset(&editor);
        shell_dispatch(&recovery, line, sizeof(line), ux_puts);
        init_poll();
    }
}
