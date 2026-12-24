/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include "rt-tool.h"
#include "rt-admin.h"

struct test {
    const char *group;
    const char *name;
    const char *alias;
    unsigned op;
};

#define USER_DEMO(group, name) { group, #name, #name "demo", 0 }
#define RT_DEMO(group, name, op) { group, #name, #name "demo", op }
#define SPECIAL_DEMO(group, name, alias) { group, #name, #alias, 0 }
static const struct test demos[] = {
#include "shell_demos.def"
};

static const char *const managed[] = {
    "utest", "secprobe", "atrandom", "hamprobe", "initrespawn",
    "overflow", "pscioff", "pscireset",
};

static int usage(int status)
{
    tool_puts("usage: rttest list | selftest | fp | fpdual | fpsmp | demo <name>\n"
              "       rttest demo log [N]\n"
              "managed tests:");
    for (unsigned i = 0; i < sizeof(managed) / sizeof(managed[0]); i++) {
        tool_puts(" ");
        tool_puts(managed[i]);
    }
    tool_puts("\n");
    return status;
}

static int list_demos(void)
{
    tool_puts("demo <name>  (e.g. demo fork, demo log 2)\n");
    for (unsigned i = 0; i < sizeof(demos) / sizeof(demos[0]); i++) {
        const struct test *d = &demos[i];

        if (!i || !tool_streq(d->group, demos[i - 1].group)) {
            if (i)
                tool_puts("\n");
            tool_puts(d->group);
            tool_puts(":");
        }
        tool_puts(" ");
        tool_puts(d->name);
    }
    return tool_puts("\n") != 0;
}

static int run(unsigned op, unsigned count)
{
    long rc = tool_syscall(ES_NR_demo, op, count, 0);

    if (rc >= 0)
        return 0;
    tool_puts("rttest: request failed\n");
    return 1;
}

int main(int argc, char **argv)
{
    if (argc < 2)
        return usage(2);
    const char *name = argv[1];
    if (argc == 2) {
        if (tool_streq(name, "list"))
            return list_demos();
        if (tool_streq(name, "help"))
            return usage(0);
        if (tool_streq(name, "selftest"))
            return run(RT_U_SELFTEST, 0);
        if (tool_streq(name, "fp"))
            return run(RT_U_FP, 0);
        if (tool_streq(name, "fpdual"))
            return run(RT_U_FPDUAL, 0);
        if (tool_streq(name, "fpsmp"))
            return run(RT_U_FPSMP, 0);
        for (unsigned i = 0; i < sizeof(managed) / sizeof(managed[0]); i++)
            if (tool_streq(name, managed[i]))
                return tool_admin(RT_ADMIN_TEST, name, 0);
    }

    int grouped = tool_streq(name, "demo");
    int index = grouped ? 2 : 1;

    if (argc <= index || argc > index + 2)
        return usage(2);
    for (unsigned i = 0; i < sizeof(demos) / sizeof(demos[0]); i++) {
        const struct test *test = &demos[i];
        unsigned count = 0;

        if (!tool_streq(argv[index], grouped ? test->name : test->alias))
            continue;
        if (argc == index + 2) {
            if (test->op != RT_U_LOGDEMO)
                return usage(2);
            const char *p = argv[index + 1];

            while (*p >= '0' && *p <= '9' && count < 64)
                count = count * 10 + (*p++ - '0');
            if (!count || *p)
                return usage(2);
        }
        /* Never execute a layout-dependent or privileged test in this ELF. */
        if (!test->op || test->op == RT_U_PSCIDEMO)
            return tool_admin(RT_ADMIN_DEMO, test->name, 0);
        return run(test->op, count);
    }
    return usage(2);
}
