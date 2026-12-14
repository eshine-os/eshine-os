/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_UTIL_H
#define ESHINE_UTIL_H

#include "kernel/include/types.h"

void *memset(void *dst, int c, u64 n);
void *memcpy(void *dst, const void *src, u64 n);
int strncmp(const char *a, const char *b, u64 n);
void util_putdec(u32 v);

#endif /* ESHINE_UTIL_H */
