/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "ramfs-common.h"

int main(void)
{
    const char *slurp_err = "unknown";
    char *j = ramfs_slurp("/etc/services.json", NULL, &slurp_err);
    cJSON *root, *svcs, *c;
    int n, rc = 1;

    if (!j) {
        printf("jsontest: slurp failed at %s\n", slurp_err);
        return 1;
    }
    root = cJSON_Parse(j);
    if (!root) {
        printf("jsontest: parse failed\n");
        goto out;
    }
    svcs = cJSON_GetObjectItem(root, "services");
    if (!cJSON_IsObject(root) || !cJSON_IsArray(svcs))
        goto invalid;
    n = cJSON_GetArraySize(svcs);
    printf("jsontest: services=%d\n", n);
    cJSON_ArrayForEach(c, svcs) {
        cJSON *nm = cJSON_GetObjectItem(c, "name");
        cJSON *md = cJSON_GetObjectItem(c, "mode");
        cJSON *wt = cJSON_GetObjectItem(c, "wait");
        cJSON *mr = cJSON_GetObjectItem(c, "max_restarts");

        if (!cJSON_IsObject(c) || !cJSON_IsString(nm) || !cJSON_IsString(md) ||
            (wt && !cJSON_IsString(wt)) || (mr && !cJSON_IsNumber(mr)))
            goto invalid;
        printf("jsontest: %s mode=%s", nm->valuestring, md->valuestring);
        if (wt)
            printf(" wait=%s", wt->valuestring);
        if (mr)
            printf(" max=%d", mr->valueint);
        printf("\n");
    }
    puts("jsontest: ok");
    rc = 0;
    goto out;
invalid:
    puts("jsontest: invalid service configuration");
out:
    cJSON_Delete(root);
    free(j);
    return rc;
}
