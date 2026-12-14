/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
/*
 * Board HAL selector (Phase 1).
 *
 * The build selects the target board via Makefile `BOARD=<name>` which injects
 * a PLAT_BOARD_<NAME> macro. Defaulting to QEMU virt preserves standalone
 * compilation of headers that include version.h / platform.h.
 */
#ifndef ESHINE_PLATFORM_H
#define ESHINE_PLATFORM_H

#if defined(PLAT_BOARD_QEMU_VIRT)
#include "platform/qemu_virt.h"
#elif !defined(PLAT_BOARD_SELECTED)
#define PLAT_BOARD_QEMU_VIRT 1
#include "platform/qemu_virt.h"
#else
#error "Unsupported target board: add a board header under hypervisor/platform/"
#endif

#endif /* ESHINE_PLATFORM_H */
