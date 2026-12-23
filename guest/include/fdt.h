/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_GUEST_FDT_H
#define ESHINE_GUEST_FDT_H

#include "miniuart.h"

#define FDT_ADDR       0x40F00000UL
#define FDT_MAGIC      0xd00dfeedu
#define FDT_TOK_BEGIN  0x1u
#define FDT_TOK_END_N  0x2u
#define FDT_TOK_PROP   0x3u
#define FDT_TOK_NOP    0x4u
#define FDT_TOK_END    0x9u

static const unsigned char *fdt_blob;
static const unsigned char *fdt_dt;
static const unsigned char *fdt_str;
static const unsigned char *fdt_dt_end;

static unsigned int fdt_be32(const unsigned char *p)
{
    return ((unsigned int)p[0] << 24) | ((unsigned int)p[1] << 16) |
           ((unsigned int)p[2] << 8) | (unsigned int)p[3];
}

static unsigned int fdt_strlen(const char *s)
{
    unsigned int n = 0;
    while (s[n]) n++;
    return n;
}

static int fdt_streq(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

static int fdt_name_eq(const char *nm, const char *comp, unsigned int clen)
{
    unsigned int i;
    for (i = 0; i < clen; i++)
        if (nm[i] != comp[i])
            return 0;
    return nm[clen] == '\0';
}

static int fdt_init(const void *blob)
{
    const unsigned char *b = (const unsigned char *)blob;
    if (fdt_be32(b) != FDT_MAGIC)
        return 0;
    if (fdt_be32(b + 20) < 16u)
        return 0;
    fdt_blob   = b;
    fdt_dt     = b + fdt_be32(b + 8);
    fdt_str    = b + fdt_be32(b + 12);
    fdt_dt_end = fdt_dt + fdt_be32(b + 36);
    return 1;
}

/* Match each path component only at its own depth. */
static const unsigned char *fdt_find(const char *path)
{
    const char *comp[8];
    unsigned int clen[8], ncomp = 0;
    const char *s;
    const unsigned char *p = fdt_dt;
    unsigned int matched = 1, open = 0;

    for (s = path + 1; *s; ) {
        comp[ncomp] = s;
        clen[ncomp] = 0;
        while (*s && *s != '/') { s++; clen[ncomp]++; }
        if (*s == '/') s++;
        if (++ncomp == 8)
            return 0;
    }
    while (p < fdt_dt_end) {
        unsigned int tok = fdt_be32(p);
        p += 4;
        if (tok == FDT_TOK_END)
            return 0;
        if (tok == FDT_TOK_NOP)
            continue;
        if (tok == FDT_TOK_BEGIN) {
            const char *nm = (const char *)p;
            p += (fdt_strlen(nm) + 4) & ~3u;
            if (matched == open && open >= 1 && open <= ncomp &&
                fdt_name_eq(nm, comp[open - 1], clen[open - 1])) {
                matched++;
                if (matched == ncomp + 1)
                    return p;
            }
            open++;
        } else if (tok == FDT_TOK_END_N) {
            if (matched == open && matched > 1)
                matched--;
            if (open > 0)
                open--;
        } else if (tok == FDT_TOK_PROP) {
            unsigned int len = fdt_be32(p);
            p += 8 + ((len + 3) & ~3u);
        } else {
            return 0;
        }
    }
    return 0;
}

/* Stop at the first child to avoid matching its properties. */
static const char *fdt_prop_str(const unsigned char *node, const char *pname)
{
    const unsigned char *p = node;
    while (p < fdt_dt_end) {
        unsigned int tok = fdt_be32(p);
        p += 4;
        if (tok == FDT_TOK_NOP)
            continue;
        if (tok != FDT_TOK_PROP)
            return 0;
        {
            unsigned int len = fdt_be32(p);
            const char *nm = (const char *)fdt_str + fdt_be32(p + 4);
            const char *data = (const char *)(p + 8);
            p += 8 + ((len + 3) & ~3u);
            if (len > 0 && fdt_streq(nm, pname))
                return data;
        }
    }
    return 0;
}

static void fdt_check(void)
{
    static const struct { const char *path; const char *tag; } probes[] = {
        { "/cpus/cpu@0",         "cpu" },
        { "/pl011@9000000",      "uart" },
        { "/virtio_mmio@a000000", "blk" },
    };
    unsigned int i;

    if (!fdt_init((const void *)FDT_ADDR)) {
        puts_uart("fdt FAIL: bad blob\n");
        return;
    }
    for (i = 0; i < sizeof(probes) / sizeof(probes[0]); i++) {
        const unsigned char *node = fdt_find(probes[i].path);
        const char *comp = node ? fdt_prop_str(node, "compatible") : 0;
        if (!comp) {
            puts_uart("fdt FAIL: ");
            puts_uart(probes[i].tag);
            puts_uart("\n");
            return;
        }
        puts_uart("fdt ok: ");
        puts_uart(probes[i].tag);
        puts_uart(" ");
        puts_uart(comp);
        puts_uart("\n");
    }
}

#endif /* ESHINE_GUEST_FDT_H */
