/* SPDX-License-Identifier: GPL-2.0-only */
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
    . = EL2_PA;

    . = ALIGN(4096);
    __text_start = .;
    .text : {
        KEEP(*(.text.boot))
        *(.text .text.*)
    } :text

    .vectors ALIGN(2048) : {
        KEEP(*(.vectors))
    } :text
    . = ALIGN(4096);
    __text_end = .;

    __rodata_start = .;
    .rodata ALIGN(4096) : { *(.rodata .rodata.*) } :rodata
    . = ALIGN(4096);
    __rodata_end = .;

    .data ALIGN(4096) : {
        __data_start = .;
        *(.data .data.*)
    } :data

    .eshine_log_mods : {
        KEEP(*(.eshine_log_mods))
    } :data

    . = ALIGN(16);
    __bss_start = .;
    .bss : { *(.bss .bss.*) *(COMMON) } :data
    . = ALIGN(8);
    __bss_end = .;

    .stack (NOLOAD) : {
        . = ALIGN(16);
        __stack_bottom = .;
        . += 0x4000;
        __stack_top = .;
    } :data

    .secstack (NOLOAD) : {
        . = ALIGN(16);
        secondary_stack_bottom = .;
        . += EL2_SEC_STACK_BYTES;
        secondary_stack_top = .;
    } :data

    . = ALIGN(4096);
    ASSERT(__bss_end <= __stack_bottom && __stack_top <= secondary_stack_bottom &&
           secondary_stack_top - secondary_stack_bottom == EL2_SEC_STACK_BYTES &&
           (secondary_stack_top & 15) == 0, "Invalid EL2 stack layout")
    ASSERT(_start == EL2_PA && . <= EL2_RECORD, "EL2 entry or record overlap")
    .reboot_record EL2_RECORD (NOLOAD) : {
        __reboot_page = .;
        KEEP(*(.reboot_record))
        . = __reboot_page + 4096;
    } :data
    __image_end = .;
    ASSERT((__image_end - (__text_start & ~0x1fffff)) <= 4 * 0x200000,
           "EL2 image exceeds the four L3 tables")

    /DISCARD/ : { *(.note*) *(.comment) *(.eh_frame*) }
}
