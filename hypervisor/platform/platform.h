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

/* Host physical RAM window (512 MiB: 0x40000000..0x5FFFFFFF) */
#define PLAT_RAM_BASE            0x40000000UL
#define PLAT_RAM_SIZE            0x20000000UL

/* Keep guest backing ranges disjoint. */
#define PLAT_VM0_RAM_PA          0x50000000UL
#define PLAT_VM0_RAM_SIZE        0x01000000UL

#define PLAT_VM1_RAM_PA          0x51000000UL
#define PLAT_VM1_RAM_SIZE        0x01000000UL

#define PLAT_VM2_RAM_PA          0x58000000UL
#define PLAT_VM2_RAM_SIZE        0x08000000UL

/* Cross-VM shared memory backing window (2 MiB between VM1 and VM2) */
#define PLAT_XVM_SHM_PA          0x52000000UL
#define PLAT_XVM_SHM_SIZE        0x00200000UL

#define PLAT_HOST_CPUS 4U

/* Aff0 for virt, Aff1 for the first four RK3588 cores. */
#define PLAT_CPU_MPIDR(cpu) ((cpu) << PLAT_CPU_AFF_SHIFT)

#include "../../guest/ipa.h"

#endif /* ESHINE_PLATFORM_H */
