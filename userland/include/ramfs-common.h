/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#ifndef TOOLS_RAMFS_COMMON_H
#define TOOLS_RAMFS_COMMON_H

#include <stdio.h>
#include <stdlib.h>

static char *ramfs_slurp(const char *path, long *out_len, const char **err_step)
{
    FILE *f = fopen(path, "rb");
    const char *step = "fopen";
    char *buf = NULL;
    long n;

    if (!f)
        goto fail;
    step = "seek-end";
    if (fseek(f, 0, SEEK_END))
        goto fail;
    step = "ftell";
    n = ftell(f);
    if (n < 0)
        goto fail;
    step = "seek-set";
    if (fseek(f, 0, SEEK_SET))
        goto fail;
    step = "malloc";
    buf = malloc((size_t)n + 1);
    if (!buf)
        goto fail;
    step = "fread";
    if (fread(buf, 1, (size_t)n, f) != (size_t)n)
        goto fail;
    buf[n] = '\0';
    if (fclose(f)) {
        f = NULL;
        step = "fclose";
        goto fail;
    }
    if (out_len)
        *out_len = n;
    if (err_step)
        *err_step = NULL;
    return buf;

fail:
    if (f)
        fclose(f);
    free(buf);
    if (err_step)
        *err_step = step;
    return NULL;
}

#endif /* TOOLS_RAMFS_COMMON_H */
