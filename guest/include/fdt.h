/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_GUEST_FDT_H
#define ESHINE_GUEST_FDT_H

#include "miniuart.h"

#define FDT_ADDR       (PLAT_GUEST_RAM_IPA + 0xf00000UL)
#define FDT_LIMIT      0x10000u
#define FDT_MAGIC      0xd00dfeedu
#define FDT_TOK_BEGIN  0x1u
#define FDT_TOK_END_N  0x2u
#define FDT_TOK_PROP   0x3u
#define FDT_TOK_NOP    0x4u
#define FDT_TOK_END    0x9u

static const unsigned char *fdt_str_end;
static const unsigned char *fdt_dt;
static const unsigned char *fdt_str;
static const unsigned char *fdt_dt_end;

static unsigned int fdt_be32(const unsigned char *p)
{
    return ((unsigned int)p[0] << 24) | ((unsigned int)p[1] << 16) |
           ((unsigned int)p[2] << 8) | (unsigned int)p[3];
}

static int fdt_terminated(const unsigned char *p, const unsigned char *end)
{
    while (p < end)
        if (!*p++)
            return 1;
    return 0;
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

static int fdt_init(const void *blob, unsigned int capacity)
{
    const unsigned char *b = blob;
    unsigned int total, dt, strings, size, names;

    if (capacity < 40 || fdt_be32(b) != FDT_MAGIC || fdt_be32(b + 20) != 17)
        return 0;
    total = fdt_be32(b + 4);
    dt = fdt_be32(b + 8);
    strings = fdt_be32(b + 12);
    names = fdt_be32(b + 32);
    size = fdt_be32(b + 36);
    if (total > capacity || dt < 40 || (dt & 3) || (size & 3) ||
        dt > strings || strings > total || size > strings - dt ||
        names > total - strings)
        return 0;
    fdt_dt = b + dt;
    fdt_dt_end = fdt_dt + size;
    fdt_str = b + strings;
    fdt_str_end = fdt_str + names;
    return 1;
}

/* Aligned cursor and block size leave a full token whenever p < end. */
static const unsigned char *fdt_property(const unsigned char *p,
                                         const char **name, unsigned int *len)
{
    unsigned int off;

    if (fdt_dt_end - p < 8)
        return 0;
    *len = fdt_be32(p);
    off = fdt_be32(p + 4);
    p += 8;
    if (*len > fdt_dt_end - p || off >= fdt_str_end - fdt_str ||
        !fdt_terminated(fdt_str + off, fdt_str_end))
        return 0;
    *name = (const char *)fdt_str + off;
    return p + ((*len + 3UL) & ~3UL);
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
            const unsigned char *end = p;
            while (end < fdt_dt_end && *end)
                end++;
            if (end == fdt_dt_end)
                return 0;
            p += (end - p + 4UL) & ~3UL;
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
            unsigned int len;
            const char *name;
            p = fdt_property(p, &name, &len);
            if (!p)
                return 0;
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
            unsigned int len;
            const char *nm;
            const unsigned char *next = fdt_property(p, &nm, &len);
            if (!next)
                return 0;
            if (fdt_streq(nm, pname))
                return fdt_terminated(p + 8, p + 8 + len) ? (const char *)p + 8 : 0;
            p = next;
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

    if (!fdt_init((const void *)FDT_ADDR, FDT_LIMIT)) {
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
