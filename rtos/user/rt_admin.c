/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "ux_common.h"
#include "rt_admin.h"

/* The init event loop owns this endpoint. Never interpret a command line
 * or accept a function address, syscall number or path from a caller. */
static void cmd_svcdemo(void)
{
    ux_svc_govern(0);
}

struct test_entry {
    const char *name;
    void (*run)(void);
    unsigned op;
};

#define USER_DEMO(group, name) { #name, cmd_##name##demo, 0 }
#define SPECIAL_msgseg cmd_msgsegdemo
#define SPECIAL_sig2 cmd_sigdemo2
#define SPECIAL_cap2 cmd_capdemo2
#define SPECIAL_DEMO(group, name, alias) { #name, SPECIAL_##name, 0 }
#define RT_DEMO(group, name, op) { #name, NULL, op }
static const struct test_entry demos[] = {
#include "shell_demos.def"
};

static void hamprobe(void)
{
    ux_svc_govern(1);
}

static const struct test_entry tests[] = {
    { "utest", cmd_utest, 0 },
    { "secprobe", cmd_secprobe, 0 },
    { "atrandom", cmd_atrandom, 0 },
    { "hamprobe", hamprobe, 0 },
    { "initrespawn", cmd_initrespawn, 0 },
    { "overflow", NULL, RT_U_OVERFLOW },
    { "pscioff", NULL, RT_U_PSCIOFF },
    { "pscireset", NULL, RT_U_PSCIRESET },
};

static long run_test(const struct test_entry *table, unsigned count, const char *name)
{
    for (unsigned i = 0; i < count; i++) {
        if (!ux_streq(name, table[i].name))
            continue;
        if (table[i].run) {
            table[i].run();
            return 0;
        }
        if (table == demos && table[i].op != RT_U_PSCIDEMO)
            return -ES_EPERM;
        return ux_sys2(ES_NR_demo, table[i].op, 0);
    }
    return -ES_EINVAL;
}

static long service(const struct rt_admin_request *r)
{
    long rc;

    switch (r->op) {
    case RT_ADMIN_RESCUE:
        rt_rescue();
        return 0;
    case RT_ADMIN_HOST:
        ux_puts("releasing console...\n");
        return ux_sys1(ES_NR_hvc, 2);
    case RT_ADMIN_EXIT:
        return ux_sys1(ES_NR_hvc, 3);
    case RT_U_HAM_ADD:
        rc = ux_sys3(ES_NR_demo, RT_U_HAM_ADD, (long)r->name, r->value);
        ux_puts(rc ? "ham: add failed\n" : "ham: added\n");
        return rc;
    case RT_U_HAM_BEAT:
        rc = ux_sys3(ES_NR_demo, RT_U_HAM_BEAT, (long)r->name, 0);
        ux_puts(rc ? "ham: no such entity\n" : "ham: beat\n");
        return rc;
    case RT_U_HAM_LS:
        return ux_sys2(ES_NR_demo, RT_U_HAM_LS, 0);
    case RT_U_CRASHINFO:
        return ux_sys2(ES_NR_demo, RT_U_CRASHINFO, r->value);
    case RT_ADMIN_DEMO:
        return run_test(demos, sizeof(demos) / sizeof(*demos), r->name);
    case RT_ADMIN_TEST:
        return run_test(tests, sizeof(tests) / sizeof(*tests), r->name);
    default:
        return -ES_EINVAL;
    }
}

void rt_admin_service(void)
{
    struct rt_admin_request req;

    if (!ux_sys2(ES_NR_admin_request, RT_ADMIN_TAKE, (long)&req)) {
        long status = service(&req);

        ux_sys2(ES_NR_admin_request, RT_ADMIN_REPLY, status);
    }
}
