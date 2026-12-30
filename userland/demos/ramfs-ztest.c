/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "zlib.h"
#include "ramfs-common.h"

int main(void)
{
    const char *src_path = "/var/log/slog";
    long n = 0;
    char *src = ramfs_slurp(src_path, &n, NULL);

    if (!src) {
        src_path = "/etc/services.json";
        src = ramfs_slurp(src_path, &n, NULL);
        if (!src) {
            printf("ztest: no input\n");
            return 1;
        }
        printf("ztest: fallback %s\n", src_path);
    }
    int rc = 1;
    uLongf clen = compressBound((uLong)n);
    unsigned char *cbuf = malloc(clen);
    unsigned char *dbuf = malloc((size_t)n + 1);
    FILE *z = NULL;
    long zn;
    unsigned char *zb = NULL;

    if (!cbuf || !dbuf) {
        printf("ztest: oom\n");
        goto out;
    }
    if (compress2(cbuf, &clen, (const Bytef *)src, (uLong)n, 6) != Z_OK) {
        printf("ztest: deflate failed\n");
        goto out;
    }
    z = fopen("/tmp/slog.z", "wb");
    if (!z) {
        printf("ztest: create failed\n");
        goto out;
    }
    if (fwrite(cbuf, 1, (size_t)clen, z) != (size_t)clen) {
        printf("ztest: write failed\n");
        goto out;
    }
    int close_rc = fclose(z);
    z = NULL;
    if (close_rc) {
        puts("ztest: close failed");
        goto out;
    }
    zb = (unsigned char *)ramfs_slurp("/tmp/slog.z", &zn, NULL);
    if (!zb || zn != (long)clen) {
        printf("ztest: readback failed\n");
        goto out;
    }
    {
        uLongf dl = (uLongf)n;

        if (uncompress(dbuf, &dl, zb, (uLong)zn) != Z_OK ||
            dl != (uLong)n ||
            memcmp(dbuf, src, (size_t)n) != 0) {
            printf("ztest: inflate MISMATCH\n");
            goto out;
        }
    }
    printf("ztest: %s %ld -> %ld bytes\n", src_path, n, (long)clen);
    printf("ztest: inflate match\n");
    rc = 0;
out:
    if (z)
        fclose(z);
    free(zb);
    free(dbuf);
    free(cbuf);
    free(src);
    return rc;
}
