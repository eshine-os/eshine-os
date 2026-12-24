/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
/* QEMU virt requires virtualization, GICv3 and 512 MiB of RAM. */
#ifndef ESHINE_PLAT_QEMU_VIRT_H
#define ESHINE_PLAT_QEMU_VIRT_H

#define PLAT_BOARD_ID            "qemu_virt"
#define PLAT_NAME                "QEMU virt"

#define PLAT_EL2_DEV_WINDOWS \
    { PLAT_GICD_BASE, 0x10000UL }, \
    { PLAT_GICR_RD_BASE, (unsigned long)PLAT_GICR_FRAMES * PLAT_GICR_STRIDE }, \
    { PLAT_UART_BASE, 0x1000UL }, \
    { PLAT_VIRTIO_MMIO_BASE, 0x200000UL }

/* GICv3 distributor and redistributor MMIO frames */
#define PLAT_GICD_BASE           0x08000000UL
#define PLAT_GICR_RD_BASE        0x080A0000UL
#define PLAT_GICR_SGI_OFFSET     0x00010000UL
#define PLAT_GICR_STRIDE         0x00020000UL

#define PLAT_IRQ_SPI_UART        33UL

/* EL2 host scheduler tick rate (100 Hz / 10 ms under QEMU TCG). */
#define PLAT_HOST_TICK_HZ        100UL

/* Console UART (ARM PL011 @ 24 MHz, 115200 8N1) */
#define PLAT_UART_HEADER         "drivers/include/pl011.h"
#define PLAT_UART_OPS            pl011_ops
#define PLAT_UART_BASE           0x09000000UL
#define PLAT_UART_IBRD           13u
#define PLAT_UART_FBRD           1u

/* virt DT SPI 16..47, one per 0x200-byte MMIO transport. */
#define PLAT_VIRTIO_INTID_BASE   48U
#define PLAT_VIRTIO_MMIO_BASE    0x0A000000UL

#endif /* ESHINE_PLAT_QEMU_VIRT_H */
