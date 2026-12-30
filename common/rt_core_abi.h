/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#ifndef RT_CORE_ABI_H
#define RT_CORE_ABI_H

#define CE_NT_PRSTATUS  1u
#define CE_NT_ESHINE    0x50000064u
#define RT_CORE_THREADS 20u
#define RT_CRASH_UWALK  4u
#define RT_CORE_STACK   128u
#define RT_CORE_BYTES   (512u + RT_CORE_THREADS * 412u)

#endif
