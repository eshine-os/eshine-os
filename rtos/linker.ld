/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
OUTPUT_ARCH(aarch64)
ENTRY(_start)

PHDRS
{
    text   PT_LOAD FLAGS(5);   /* R-X */
    rodata PT_LOAD FLAGS(4);   /* R-- */
    data   PT_LOAD FLAGS(6);   /* RW- */
    user   PT_LOAD FLAGS(5);   /* R-X */
    user_data PT_LOAD FLAGS(6); /* RW- */
}

SECTIONS
{
    /* Separate executable and writable user pages at a page boundary. */
    .user BOOT_SP : {
        __user_start = .;
        rtos/user/rt_shell.o(.text* .rodata*)
        rtos/user/rt_init.o(.text* .rodata*)
        rtos/user/rt_admin.o(.text* .rodata*)
        rtos/user/rt_rescue.o(.text* .rodata*)
        common/shell_core_rt.o(.text* .rodata*)
        rtos/user/ux_demos_core.o(.text* .rodata*)
        rtos/user/ux_demos_posix.o(.text* .rodata*)
        rtos/user/ux_elf.o(.text* .rodata*)
        rtos/user/ux_svc_gov.o(.text* .rodata*)
        . = ALIGN(4096);
    } :user
    .user.data : {
        __user_rw_start = .;
        rtos/user/rt_shell.o(.data*)
        rtos/user/rt_init.o(.data*)
        rtos/user/rt_admin.o(.data*)
        rtos/user/rt_rescue.o(.data*)
        common/shell_core_rt.o(.data*)
        rtos/user/ux_demos_core.o(.data*)
        rtos/user/ux_demos_posix.o(.data*)
        rtos/user/ux_elf.o(.data*)
        rtos/user/ux_svc_gov.o(.data*)
        . = ALIGN(8);
        __user_bss_start = .;
        rtos/user/rt_shell.o(.bss* COMMON)
        rtos/user/rt_init.o(.bss* COMMON)
        rtos/user/rt_admin.o(.bss* COMMON)
        rtos/user/rt_rescue.o(.bss* COMMON)
        common/shell_core_rt.o(.bss* COMMON)
        rtos/user/ux_demos_core.o(.bss* COMMON)
        rtos/user/ux_demos_posix.o(.bss* COMMON)
        rtos/user/ux_elf.o(.bss* COMMON)
        rtos/user/ux_svc_gov.o(.bss* COMMON)
        . = ALIGN(4096);
        __user_bss_end = .;
        __user_end = .;
    } :user_data
    ASSERT(__user_end <= VM0_DTB, "user image overlaps DTB")
    . = GUEST_IPA;
    .text : { KEEP(*(.text.boot)) *(.text .text.*) } :text
    .vectors ALIGN(0x800) : { KEEP(*(.vectors)) } :text
    .rodata : { *(.rodata .rodata.*) } :rodata
    .ex_table ALIGN(8) : {
        __ex_table_start = .;
        KEEP(*(.ex_table))
        __ex_table_end = .;
    } :rodata
    .data : { *(.data .data.*) } :data

    .eshine_log_mods : {
        KEEP(*(.eshine_log_mods))
    } :data
    . = ALIGN(16);
    __bss_start = .;
    .bss : { *(.bss .bss.*) *(COMMON) } :data
    . = ALIGN(8);
    __bss_end = .;
    .stack (NOLOAD) : { . = ALIGN(16); . += 0x2000; __stack_top = .; } :data
    .cpu1stack (NOLOAD) : { . = ALIGN(16); . += 0x1000; __cpu1_stack_top = .; } :data
    ASSERT(_start == GUEST_IPA, "invalid RTOS entry")
    ASSERT(. <= VM0_RECORD, "kernel overlaps retained panic page")
    .kdump VM0_RECORD (NOLOAD) : {
        __kdump = .;
        . += 0x1000;
    } :NONE
    /DISCARD/ : { *(.note*) *(.comment) *(.eh_frame*) }
}
