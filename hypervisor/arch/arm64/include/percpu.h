/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_ARM64_PERCPU_H
#define ESHINE_ARM64_PERCPU_H

/* TPIDR_EL2 indexes the pointer table and exception stacks in both entry paths. */
#define EL2_VCPU_PTR_SHIFT 3
#define EL2_EXCP_STACK_SHIFT 12
#define EL2_EXCP_STACK_SIZE (1 << EL2_EXCP_STACK_SHIFT)

#endif
