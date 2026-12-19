/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_CNTP_H
#define ESHINE_CNTP_H

#include <stdbool.h>

#include "kernel/include/types.h"

struct vcpu;

bool cntp_sysreg_handle(struct vcpu *v, u32 iss);
void cntp_dump(void);

#endif /* ESHINE_CNTP_H */
