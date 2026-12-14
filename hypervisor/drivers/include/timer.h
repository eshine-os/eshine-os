/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_TIMER_H
#define ESHINE_TIMER_H

#include "kernel/include/types.h"

void timer_init(void);
void timer_handler(void);
u64  timer_ticks(void);

#endif /* ESHINE_TIMER_H */
