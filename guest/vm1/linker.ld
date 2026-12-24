/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
OUTPUT_ARCH(aarch64)
ENTRY(_start)

PHDRS
{
    text   PT_LOAD FLAGS(5);   /* R-X */
    rodata PT_LOAD FLAGS(4);   /* R-- */
    data   PT_LOAD FLAGS(6);   /* RW- */
}

SECTIONS
{
    . = GUEST_IPA;
    .text : { KEEP(*(.text.boot)) *(.text .text.*) } :text
    .vectors ALIGN(0x800) : { KEEP(*(.vectors)) } :text
    .rodata : { *(.rodata .rodata.*) } :rodata
    .data : { *(.data .data.*) } :data
    . = ALIGN(16);
    __bss_start = .;
    .bss : { *(.bss .bss.*) *(COMMON) } :data
    . = ALIGN(8);
    __bss_end = .;
    .stack (NOLOAD) : { . = ALIGN(16); . += 0x2000; __stack_top = .; } :data
    ASSERT(_start == GUEST_IPA && . <= VM1_DTB, "VM1 entry or DTB overlap")
    /DISCARD/ : { *(.note*) *(.comment) *(.eh_frame*) }
}
