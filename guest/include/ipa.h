/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#ifndef GUEST_IPA_H
#define GUEST_IPA_H

/*
 * Guest virtual machine IPA contract (matches tools/dtb/eshine-*.dts).
 * Distinct from host physical addresses so guests remain portable across
 * boards.
 */
#define PLAT_GUEST_RAM_IPA         0x40000000UL
#define PLAT_GUEST_RAM_IPA_END     0x80000000UL
#define PLAT_GUEST_UART_IPA        0x09000000UL
#define PLAT_GUEST_GICD_IPA        0x08000000UL
#define PLAT_GUEST_GICR_IPA        0x080A0000UL
#define PLAT_GUEST_VIRTIO_BLK_IPA    0x0A000000UL
#define PLAT_GUEST_VIRTIO_NET_IPA    0x0A001000UL
#define PLAT_GUEST_VIRTIO_RNG_IPA    0x0A003000UL
#define PLAT_GUEST_VIRTIO_CON_IPA    0x0A004000UL
#define PLAT_GUEST_VIRTIO_VSOCK_IPA  0x0A005000UL
#define PLAT_XVM_SHM_IPA             0x41200000UL

#endif
