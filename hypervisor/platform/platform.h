/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
/*
 * Board HAL selector (Phase 2).
 *
 * The build selects the target board via Makefile `BOARD=<name>` which injects
 * a PLAT_BOARD_<NAME> macro. Defaulting to QEMU virt preserves standalone
 * compilation of headers that include version.h / platform.h.
 */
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

/* Aff0 for virt, Aff1 for the first four RK3588 cores. */
#define PLAT_CPU_MPIDR(cpu) ((cpu) << PLAT_CPU_AFF_SHIFT)

/*
 * Guest virtual machine IPA contract (matches tools/dtb/eshine-*.dts).
 * Distinct from host physical addresses so guests remain portable across boards.
 */
#define PLAT_GUEST_RAM_IPA         0x40000000UL
#define PLAT_GUEST_RAM_IPA_END     0x80000000UL
#define PLAT_GUEST_UART_IPA        0x09000000UL
#define PLAT_GUEST_GICD_IPA        0x08000000UL
#define PLAT_GUEST_GICR_IPA        0x080A0000UL
#define PLAT_GUEST_VIRTIO_BLK_IPA  0x0A000000UL
#define PLAT_GUEST_VIRTIO_NET_IPA  0x0A001000UL
#define PLAT_XVM_SHM_IPA           0x41200000UL

#endif /* ESHINE_PLATFORM_H */
