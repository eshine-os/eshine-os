/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef RT_BYTE_RING_H
#define RT_BYTE_RING_H

/* The caller serializes access and owns the backing array. */
struct rt_byte_ring {
    u32 head, count;
};

static inline u32 rt_ring_read(struct rt_byte_ring *q, const char *buf, u32 cap,
                               char *out, u32 limit)
{
    u32 n = limit < q->count ? limit : q->count;

    for (u32 i = 0; i < n; i++)
        out[i] = buf[(q->head + i) % cap];
    q->head = (q->head + n) % cap;
    q->count -= n;
    return n;
}

static inline bool rt_ring_write(struct rt_byte_ring *q, char *buf, u32 cap,
                                 const void *data, u32 n)
{
    const char *in = data;

    if (n > cap - q->count)
        return false;
    for (u32 i = 0; i < n; i++)
        buf[(q->head + q->count + i) % cap] = in[i];
    q->count += n;
    return true;
}

#endif
