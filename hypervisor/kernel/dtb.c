/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
asm(".section .rodata\n"
    ".balign 8\n"
    ".global eshine_dtb\n"
    "eshine_dtb:\n"
    ".incbin \"tools/dtb/eshine-vm.dtb\"\n"
    ".global eshine_dtb_end\n"
    "eshine_dtb_end:\n"
    ".balign 8\n"
    ".global eshine_linux_dtb\n"
    "eshine_linux_dtb:\n"
    ".incbin \"tools/dtb/eshine-linux.dtb\"\n"
    ".global eshine_linux_dtb_end\n"
    "eshine_linux_dtb_end:\n");
