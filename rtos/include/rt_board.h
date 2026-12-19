/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef RT_BOARD_H
#define RT_BOARD_H

#include "ipa.h"

/* Both hosts present the same VM0 devices. Keep shared objects board-neutral. */
#if defined(PLAT_BOARD_QEMU_VIRT) == defined(PLAT_BOARD_RK3588)
#error "Select exactly one supported VM0 board"
#endif

#define RT_RAM_BASE    PLAT_GUEST_RAM_IPA
#define RT_UART_BASE   PLAT_GUEST_UART_IPA
#define RT_GICD_BASE   PLAT_GUEST_GICD_IPA
#define RT_GICR_BASE   PLAT_GUEST_GICR_IPA
#define RT_VIRTIO_BASE PLAT_GUEST_VIRTIO_BLK_IPA
#define RT_XVM_BASE    PLAT_XVM_SHM_IPA

/* The bootstrap tables map one 2 MiB block for both GIC regions. */
_Static_assert((RT_GICD_BASE >> 21) == (RT_GICR_BASE >> 21),
               "VM0 redistributors outside GIC block");
_Static_assert(RT_RAM_BASE == (1UL << 30) &&
               RT_XVM_BASE == RT_RAM_BASE + (9UL << 21),
               "VM0 linker and translation slots require fixed IPAs");
#endif
