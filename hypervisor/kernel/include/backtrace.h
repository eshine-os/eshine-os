/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_BACKTRACE_H
#define ESHINE_BACKTRACE_H

#include "kernel/include/types.h"

void el2_backtrace_dump(u64 fp, u64 elr);

#endif /* ESHINE_BACKTRACE_H */
