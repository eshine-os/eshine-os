/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#ifndef RT_TOOL_ADMIN_H
#define RT_TOOL_ADMIN_H
#include "rt-tool.h"
#include "rt_admin.h"

static inline int tool_admin(unsigned op, const char *name, unsigned value)
{
    struct rt_admin_request request = { RT_ADMIN_VERSION, op, value, {0} };

    for (unsigned i = 0; name && name[i]; i++) {
        if (i >= sizeof(request.name) - 1) {
            tool_puts("admin: name too long\n");
            return 2;
        }
        request.name[i] = name[i];
    }
    long rc = tool_syscall(ES_NR_admin_request, RT_ADMIN_SUBMIT, (long)&request, 0);
    if (rc < 0)
        tool_puts("admin: request denied or failed\n");
    return rc < 0;
}
#endif
