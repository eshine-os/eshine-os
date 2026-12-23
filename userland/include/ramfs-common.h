/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#ifndef TOOLS_RAMFS_COMMON_H
#define TOOLS_RAMFS_COMMON_H

#include <stdio.h>
#include <stdlib.h>

static char *ramfs_slurp(const char *path, long *out_len, const char **err_step)
{
    FILE *f = fopen(path, "rb");
    long n;
    char *buf;

    if (!f) {
        if (err_step)
            *err_step = "fopen";
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        if (err_step)
            *err_step = "seek-end";
        fclose(f);
        return NULL;
    }
    n = ftell(f);
    if (n < 0) {
        if (err_step)
            *err_step = "ftell";
        fclose(f);
        return NULL;
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        if (err_step)
            *err_step = "seek-set";
        fclose(f);
        return NULL;
    }
    buf = malloc((size_t)n + 1);
    if (!buf) {
        if (err_step)
            *err_step = "malloc";
        fclose(f);
        return NULL;
    }
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) {
        if (err_step)
            *err_step = "fread";
        fclose(f);
        free(buf);
        return NULL;
    }
    buf[n] = '\0';
    fclose(f);
    if (out_len)
        *out_len = n;
    return buf;
}

#endif /* TOOLS_RAMFS_COMMON_H */
