/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#ifndef RT_ADMIN_H
#define RT_ADMIN_H

/* Private VM0 rendezvous. No client-supplied identity or pointers. */
#define RT_ADMIN_VERSION 1u

enum rt_admin_action { RT_ADMIN_SUBMIT, RT_ADMIN_TAKE, RT_ADMIN_REPLY };
enum {
    RT_ADMIN_HOST = 0x1000, RT_ADMIN_EXIT, RT_ADMIN_RESCUE,
    RT_ADMIN_DEMO, RT_ADMIN_TEST,
};

struct rt_admin_request {
    unsigned version;
    unsigned op;
    unsigned value;
    char name[24];
};

#endif
