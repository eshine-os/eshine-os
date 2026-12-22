/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#ifndef GUEST_XVM_H
#define GUEST_XVM_H

#include <stddef.h>

/* The writer may reuse text once ack catches up with seq. */
struct xvm_win {
    volatile unsigned long long seq;
    volatile unsigned long long ack;
    char text[64];
};

_Static_assert(sizeof(struct xvm_win) == 80, "xvm_win size ABI mismatch");
_Static_assert(offsetof(struct xvm_win, seq) == 0, "xvm_win.seq offset mismatch");
_Static_assert(offsetof(struct xvm_win, ack) == 8, "xvm_win.ack offset mismatch");
_Static_assert(offsetof(struct xvm_win, text) == 16, "xvm_win.text offset mismatch");

#endif /* GUEST_XVM_H */
