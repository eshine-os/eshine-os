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

static const char *jsv_str(const char *v, char *out, u32 cap)
{
    const char *p = v;
    u32 n = 0;

    if (*p != '"')
        return v;
    p++;
    while (*p && *p != '"' && n + 1 < cap)
        out[n++] = *p++;
    out[n] = '\0';
    if (*p == '"')
        p++;
    return p;
}

static long jsv_int(const char *v)
{
    long r = 0;
    int neg = 0;

    if (*v == '-') {
        neg = 1;
        v++;
    }
    while (*v >= '0' && *v <= '9')
        r = r * 10 + (*v++ - '0');
    return neg ? -r : r;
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
    char name[12];
    char path[24];
    char mode[10];
    char wait_file[24];
    u32 max_restarts;
};

void ux_svc_govern(void)
{
    static char doc[512];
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

            if (got + 64 > sizeof(doc))
                break;
            r = ux_sys3(ES_NR_fdread, fd, (long)(doc + got), 64);
            if (r <= 0)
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

        s->name[0] = s->path[0] = s->mode[0] = s->wait_file[0] = 0;
        s->max_restarts = 0;
        if ((v = js_key(obj, "name")))
            jsv_str(v, s->name, sizeof(s->name));
        if ((v = js_key(obj, "path")))
            jsv_str(v, s->path, sizeof(s->path));
        if ((v = js_key(obj, "mode")))
            jsv_str(v, s->mode, sizeof(s->mode));
        if ((v = js_key(obj, "wait")))
            jsv_str(v, s->wait_file, sizeof(s->wait_file));
        if ((v = js_key(obj, "max_restarts")))
            s->max_restarts = (u32)jsv_int(v);
        if (!s->name[0] || !s->path[0])
            goto skip;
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

    for (i = 0; i < n; i++) {
        struct svc_def *s = &sv[i];
        char *argv[4];
        int argc;
        u32 rs;

        ux_puts("svc: ");
        ux_puts(s->name);
        ux_puts(" start\n");
        if (s->wait_file[0]) {
            u32 t;
            long pd;

            ux_puts("svc: ");
            ux_puts(s->name);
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
            ux_puts(s->name);
            ux_puts(" gate open\n");
        }
        argc = ux_split(s->path, argv, 4);
        if (argc <= 0)
            continue;
        for (rs = 0;; rs++) {
            long st = 0;
            long pid = ux_spawn_exec(argv[0], argc, argv);

            if (pid < 0) {
                ux_puts("svc: spawn failed\n");
                break;
            }
            ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
            if (s->mode[0] == 'r') {
                if (rs >= s->max_restarts) {
                    ux_puts("svc: ");
                    ux_puts(s->name);
                    ux_puts(" giving up\n");
                    break;
                }
                ux_puts("svc: ");
                ux_puts(s->name);
                ux_puts(" restart\n");
                continue;
            }
            ux_puts("svc: ");
            ux_puts(s->name);
            ux_puts(" exited\n");
            break;
        }
    }
    ux_puts("svc: governed\n");
}
