/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
/* Standalone header builds default to QEMU virt. */
#ifndef ESHINE_PLATFORM_H
#define ESHINE_PLATFORM_H

#if defined(PLAT_BOARD_QEMU_VIRT)
#include "platform/qemu_virt.h"
#elif defined(PLAT_BOARD_RK3588)
#include "platform/rk3588.h"
#elif !defined(PLAT_BOARD_SELECTED)
#define PLAT_BOARD_QEMU_VIRT 1
#include "platform/qemu_virt.h"
#else
#error "Unsupported target board: add a board header under hypervisor/platform/"
#endif

#include "resources.h"

/* Aff0 for virt, Aff1 for the first four RK3588 cores. */
#define PLAT_CPU_MPIDR(cpu) ((cpu) << PLAT_CPU_AFF_SHIFT)

#include "ipa.h"

#endif /* ESHINE_PLATFORM_H */
