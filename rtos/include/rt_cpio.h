/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef RT_CPIO_H
#define RT_CPIO_H

static inline u32 rf_hex8(const char *p)
{
    u32 v = 0, i;

    for (i = 0; i < 8; i++) {
        char c = p[i];
        u32 d;

        if (c >= '0' && c <= '9')
            d = (u32)(c - '0');
        else if (c >= 'A' && c <= 'F')
            d = (u32)(c - 'A' + 10);
        else if (c >= 'a' && c <= 'f')
            d = (u32)(c - 'a' + 10);
        else
            return 0;
        v = (v << 4) | d;
    }
    return v;
}

#endif /* RT_CPIO_H */
