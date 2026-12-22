/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
/*
 * Enter EL2 with the MMU off and UART2 configured by the loader.
 * Reserve 512 MiB at 0x40000000 for EL2, guest RAM and shared memory.
 * This configuration has only been checked at build time.
 */
#ifndef ESHINE_PLAT_RK3588_H
#define ESHINE_PLAT_RK3588_H

#define PLAT_BOARD_ID            "rk3588"
#define PLAT_NAME                "RK3588"

/* Host CPUs 0..3 use Aff1, with Aff0, Aff2 and Aff3 zero. */
#define PLAT_CPU_AFF_SHIFT       8
#define PLAT_GICR_FRAMES         8U

#define PLAT_EL2_DEV_WINDOWS PLAT_GICD_BASE, PLAT_UART_BASE

/* GIC-600 (GICv3) distributor and redistributor MMIO frames (L1 slot 3) */
#define PLAT_GICD_BASE           0xFE600000UL
#define PLAT_GICR_RD_BASE        0xFE680000UL
#define PLAT_GICR_SGI_OFFSET     0x00010000UL
#define PLAT_GICR_STRIDE         0x00020000UL

/* Physical debug console IRQ: UART2 = GIC_SPI 333 -> INTID 365 */
#define PLAT_IRQ_SPI_UART        365UL

/* EL2 host scheduler tick rate (1000 Hz / 1 ms on native hardware). */
#define PLAT_HOST_TICK_HZ        1000UL

/* Preserve the UART2 baud rate set by U-Boot. */
#define PLAT_UART_HEADER         "drivers/include/uart8250.h"
#define PLAT_UART_OPS            uart8250_ops
#define PLAT_UART_BASE           0xFEB50000UL
#define PLAT_UART_REG_SHIFT      2u
#define PLAT_UART_REG_WIDTH      32u
#define PLAT_UART_DIVISOR        0u

/*
 * No host VirtIO MMIO hardware on RK3588 (guests still get emulated VirtIO).
 */
#define PLAT_VIRTIO_MMIO_BASE    0UL

#endif /* ESHINE_PLAT_RK3588_H */
