/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "ux_internal.h"

/* The linker places this translation unit in the EL0 image. */

static const char *js_ws(const char *p)
{
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')
        p++;
    return p;
}

static int jsv_str(const char *v, char *out, u32 cap)
{
    const char *p = v;
    u32 n = 0;

    if (*p != '"')
        return -1;
    p++;
    while (*p && *p != '"' && n + 1 < cap)
        out[n++] = *p++;
    out[n] = '\0';
    return *p == '"' ? 0 : -1;
}

static const char *js_key(const char *obj, const char *key)
{
    const char *p = js_ws(obj);

    if (*p == '{')
        p = js_ws(p + 1);
    while (*p && *p != '}') {
        const char *a, *s;

        if (*p == ',')
            p = js_ws(p + 1);
        if (*p != '"')
            return NULL;
        p++;
        a = p;
        while (*p && *p != '"')
            p++;
        if (*p != '"')
            return NULL;
        s = a;
        { const char *q = key;
          while (s < p && *q && *s == *q) { s++; q++; }
          if (*q == 0 && s == p) {
              p = js_ws(p + 1);
              if (*p != ':')
                  return NULL;
              return js_ws(p + 1);
          }
        }
        p = js_ws(p + 1);
        if (*p != ':')
            return NULL;
        p = js_ws(p + 1);
        if (*p == '"') {
            p++;
            while (*p && *p != '"') p++;
            if (*p) p++;
        } else {
            while (*p && *p != ',' && *p != '}') p++;
        }
        p = js_ws(p);
    }
    return NULL;
}

#define SVC_MAX 4u

struct svc_def {
    struct ham_policy policy;
    char path[24];
    char wait_file[24];
    int probe;
};

static int matches(const char *v, const char *word)
{
    if (!v || *v++ != '"')
        return 0;
    while (*word && *v == *word) {
        v++;
        word++;
    }
    return !*word && *v == '"';
}

static int number(const char *obj, const char *key, u32 *out)
{
    const char *v = js_key(obj, key);
    u32 n = 0;

    if (!v)
        return 0;
    if (*v < '0' || *v > '9')
        return -1;
    while (*v >= '0' && *v <= '9') {
        if (n > 9999999u)
            return -1;
        n = n * 10 + (*v++ - '0');
    }
    v = js_ws(v);
    if (*v != ',' && *v != '}')
        return -1;
    *out = n;
    return 0;
}

static int parse_policy(const char *obj, struct ham_policy *p)
{
    static const char *const keys[] = {
        "on_missed", "on_timeout", "on_error", "on_exit"
    };

    if (number(obj, "heartbeat", &p->heartbeat) ||
        number(obj, "timeout", &p->timeout) ||
        number(obj, "max_restarts", &p->limit) || p->limit > 255)
        return -1;
    for (u32 i = 0; i < HAM_COUNT; i++) {
        const char *v = js_key(obj, keys[i]);

        if (!v)
            continue;
        if (matches(v, "log"))
            p->action[i] = HAM_LOG;
        else if (matches(v, "restart"))
            p->action[i] = HAM_RESTART;
        else
            return -1;
    }
    return 0;
}

/* Only the explicit probe command enters this frame. Stay alive across
 * both deadlines, then return a nonzero status to exercise the budget. */
static void probe_entry(u64 ticks)
{
    if (ux_sys0(ES_NR_cap_get) == (CAP_MM | CAP_VFS) &&
        ux_sys2(ES_NR_demo, RT_U_HAM_LS, 0) == -ES_EPERM &&
        ux_sys3(ES_NR_socket, 2, 2, 17) == -ES_EPERM)
        ux_puts("ham: restricted child ok\n");
    ux_sleep_ticks((u32)ticks);
    ux_sys1(ES_NR_exit, 1);
    __builtin_unreachable();
}

static long launch(struct svc_def *s, int argc, char **argv)
{
    static char probe_stack[2048] __attribute__((aligned(16)));
    long pid = ux_sys0(ES_NR_fork);

    if (pid != RT_FORK_MAGIC)
        return pid;
    /* The image loader needs mapping and file access only. */
    if (ux_sys1(ES_NR_cap_drop, ~(CAP_MM | CAP_VFS)) == 0) {
        if (s->probe)
            ux_sys3(ES_NR_exec_setup, (long)probe_entry,
                    (long)(probe_stack + sizeof(probe_stack)), s->policy.timeout + 5);
        else
            ux_exec(argv[0], argc, argv, -1);
    }
    ux_sys1(ES_NR_exit, 1);
    __builtin_unreachable();
}

static long wait_service(long pid, long *status, int nohang)
{
    long rc;

    do {
        rc = ux_sys3(ES_NR_wait4, pid, (long)status, nohang);
    } while (rc == -ES_EINTR);
    return rc;
}

static long stop_service(long pid, long action)
{
    long status;
    long rc = ux_sys2(ES_NR_kill, pid, 9);

    /* The child may have exited between the policy decision and kill. */
    if (rc < 0 && rc != -ES_ESRCH)
        return rc;
    rc = wait_service(pid, &status, 0);
    if (rc != pid)
        return rc < 0 ? rc : -1;
    return action;
}

static long supervise(struct ham_policy *p, long pid, u32 retries)
{
    long status = 0;
    int timed = p->heartbeat || p->timeout;
    long action = ux_sys4(ES_NR_demo, RT_U_HAM_ARM, (long)p, retries, pid);

    if (action < 0)
        return stop_service(pid, action);
    for (;;) {
        long r = wait_service(pid, &status, timed);

        if (r == pid)
            return ux_sys2(ES_NR_demo, RT_U_HAM_EXIT, status);
        if (r < 0)
            return r;
        action = ux_sys2(ES_NR_demo, RT_U_HAM_POLL, 0);
        if (action < 0 || action == HAM_RESTART || action == HAM_TRIP)
            return stop_service(pid, action);
        ux_sleep_ticks(1);
    }
}

void ux_svc_govern(int probe)
{
    static char doc[1025];
    struct svc_def sv[SVC_MAX];
    u32 n = 0, i;
    long fd;
    const char *arr, *obj;

    fd = ux_sys1(ES_NR_fdopen, (long)"/etc/services.json");
    if (fd < 0) {
        ux_puts("svc: no /etc/services.json\n");
        return;
    }
    {
        u32 got = 0;

        for (;;) {
            long r;

            if (got + 64 > sizeof(doc)) {
                ux_sys1(ES_NR_fdclose, fd);
                ux_puts("svc: manifest too large\n");
                return;
            }
            r = ux_sys3(ES_NR_fdread, fd, (long)(doc + got), 64);
            if (r < 0) {
                ux_sys1(ES_NR_fdclose, fd);
                ux_puts("svc: manifest read failed\n");
                return;
            }
            if (!r)
                break;
            got += (u32)r;
        }
        doc[got] = '\0';
    }
    ux_sys1(ES_NR_fdclose, fd);

    arr = js_key(doc, "services");
    if (!arr || *arr != '[') {
        ux_puts("svc: manifest parse failed\n");
        return;
    }
    obj = js_ws(arr + 1);
    while (*obj == '{' && n < SVC_MAX) {
        struct svc_def *s = &sv[n];
        const char *v;

        /* EL0 cannot call the kernel memset for aggregate initialization. */
        for (u32 k = 0; k < sizeof(*s); k++)
            ((volatile u8 *)s)[k] = 0;
        s->probe = matches(js_key(obj, "mode"), "probe");
        if (s->probe != probe)
            goto skip;
        v = js_key(obj, "name");
        if (!v || jsv_str(v, s->policy.name, sizeof(s->policy.name)) ||
            !s->policy.name[0] ||
            ((v = js_key(obj, "path")) && jsv_str(v, s->path, sizeof(s->path))) ||
            (!probe && !s->path[0]) ||
            ((v = js_key(obj, "wait")) && jsv_str(v, s->wait_file, sizeof(s->wait_file))) ||
            parse_policy(obj, &s->policy)) {
            ux_puts("svc: invalid policy\n");
            return;
        }
        n++;
skip:
        while (*obj && *obj != '}')
            obj++;
        if (*obj)
            obj++;
        obj = js_ws(obj);
        if (*obj == ',')
            obj = js_ws(obj + 1);
    }

    if (*obj != ']') {
        ux_puts("svc: invalid service list\n");
        return;
    }
    for (i = 0; i < n; i++) {
        struct svc_def *s = &sv[i];
        char *argv[4];
        int argc;
        u32 rs;

        ux_puts("svc: ");
        ux_puts(s->policy.name);
        ux_puts(" start\n");
        if (s->wait_file[0]) {
            u32 t;
            long pd;

            ux_puts("svc: ");
            ux_puts(s->policy.name);
            ux_puts(" gate ");
            ux_puts(s->wait_file);
            ux_puts("\n");
            for (t = 0; t < 100; t++) {
                pd = ux_sys1(ES_NR_fdopen, (long)s->wait_file);
                if (pd >= 0) {
                    ux_sys1(ES_NR_fdclose, pd);
                    break;
                }
                ux_sleep_ticks(1);
            }
            ux_puts("svc: ");
            ux_puts(s->policy.name);
            if (t == 100) {
                ux_puts(" gate timeout\n");
                continue;
            }
            ux_puts(" gate open\n");
        }
        argc = ux_split(s->path, argv, 4);
        if (!probe && argc <= 0)
            continue;
        for (rs = 0;; rs++) {
            long action, pid = launch(s, argc, argv);

            if (pid < 0) {
                ux_puts("svc: spawn failed\n");
                break;
            }
            action = supervise(&s->policy, pid, rs);
            if (action < 0) {
                ux_puts("svc: supervision failed\n");
                break;
            }
            if (action == HAM_TRIP) {
                ux_puts("svc: ");
                ux_puts(s->policy.name);
                ux_puts(" giving up\n");
                break;
            }
            if (action == HAM_RESTART) {
                ux_puts("svc: ");
                ux_puts(s->policy.name);
                ux_puts(" restart\n");
                continue;
            }
            ux_puts("svc: ");
            ux_puts(s->policy.name);
            ux_puts(" exited\n");
            break;
        }
    }
    ux_puts("svc: governed\n");
}
