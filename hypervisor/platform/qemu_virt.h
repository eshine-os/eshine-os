/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
/* QEMU virt requires virtualization, GICv3 and 512 MiB of RAM. */
#ifndef ESHINE_PLAT_QEMU_VIRT_H
#define ESHINE_PLAT_QEMU_VIRT_H

#define PLAT_BOARD_ID            "qemu_virt"
#define PLAT_NAME                "QEMU virt"

/* The host uses four CPUs starting at affinity zero. */
#define PLAT_CPU_AFF_SHIFT       0
#define PLAT_GICR_FRAMES         4U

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

#define PLAT_VIRTIO_MMIO_BASE    0x0A000000UL

#endif /* ESHINE_PLAT_QEMU_VIRT_H */
