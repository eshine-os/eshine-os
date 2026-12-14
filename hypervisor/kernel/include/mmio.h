/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_MMIO_H
#define ESHINE_MMIO_H

#include "kernel/include/types.h"

struct vcpu;

void mmio_dispatch(struct vcpu *v, u64 esr) __attribute__((noreturn));

#endif /* ESHINE_MMIO_H */
