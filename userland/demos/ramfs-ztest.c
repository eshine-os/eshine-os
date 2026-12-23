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
    {
        uLongf clen = compressBound((uLong)n);
        unsigned char *cbuf = malloc(clen);
        unsigned char *dbuf = malloc((size_t)n + 1);
        FILE *z;
        long zn;
        unsigned char *zb;

        if (!cbuf || !dbuf) {
            printf("ztest: oom\n");
            return 1;
        }
        if (compress2(cbuf, &clen, (const Bytef *)src, (uLong)n, 6) != Z_OK) {
            printf("ztest: deflate failed\n");
            return 1;
        }
        z = fopen("/tmp/slog.z", "wb");
        if (!z) {
            printf("ztest: create failed\n");
            return 1;
        }
        if (fwrite(cbuf, 1, (size_t)clen, z) != (size_t)clen) {
            printf("ztest: write failed\n");
            return 1;
        }
        fclose(z);
        zb = (unsigned char *)ramfs_slurp("/tmp/slog.z", &zn, NULL);
        if (!zb || zn != (long)clen) {
            printf("ztest: readback failed\n");
            return 1;
        }
        {
            uLongf dl = (uLongf)n;

            if (uncompress(dbuf, &dl, zb, (uLong)zn) != Z_OK ||
                dl != (uLong)n ||
                memcmp(dbuf, src, (size_t)n) != 0) {
                printf("ztest: inflate MISMATCH\n");
                return 1;
            }
        }
        printf("ztest: %s %ld -> %ld bytes\n", src_path, n, (long)clen);
        printf("ztest: inflate match\n");
        return 0;
    }
}
