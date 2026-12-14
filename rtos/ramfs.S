/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */

    .section .rodata
    .global rt_ramfs_start
rt_ramfs_start:
    .incbin "rtos/ramfs.cpio"
    .global rt_ramfs_end
rt_ramfs_end:
