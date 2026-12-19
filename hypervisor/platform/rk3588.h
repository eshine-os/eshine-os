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
#define PLAT_NAME                "Rockchip RK3588"

/* The host uses four CPUs starting at affinity zero. */
#define PLAT_CPU_AFF_SHIFT       8
#define PLAT_GICR_FRAMES         8U

/* Host physical RAM slice (512 MiB: 0x40000000..0x5FFFFFFF) */
#define PLAT_RAM_BASE            0x40000000UL
#define PLAT_RAM_SIZE            0x20000000UL

/* Per-VM static RAM placement (non-overlapping physical windows) */
#define PLAT_VM0_RAM_PA          0x50000000UL
#define PLAT_VM0_RAM_SIZE        0x01000000UL

#define PLAT_VM1_RAM_PA          0x51000000UL
#define PLAT_VM1_RAM_SIZE        0x01000000UL

#define PLAT_VM2_RAM_PA          0x58000000UL
#define PLAT_VM2_RAM_SIZE        0x08000000UL

/* Cross-VM shared memory backing window (2 MiB between VM1 and VM2) */
#define PLAT_XVM_SHM_PA          0x52000000UL
#define PLAT_XVM_SHM_SIZE        0x00200000UL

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
