/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
/* eshine-rtos:IPA 0x40000000(宿主 PA 0x50000000,VM0 槽)。
 * .stack 为引导任务(idle)栈;各任务栈为 rt_task.c 内静态阵列。 */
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
    /* 壳代码和数据同在用户窗，页对齐后分别映射为 RX 和 RW。 */
    /* 站29:__user_start/__user_end=进程 1 的镜像 VMA 申报界
     * (rt_as.c eager 预映与 fork 拷贝循此;页对齐收口)。 */
    .user 0x40200000 : {
        __user_start = .;
        rtos/rt_shell.o(.text* .rodata*)
        . = ALIGN(4096);
    } :user
    .user.data : {
        __user_rw_start = .;
        rtos/rt_shell.o(.data* .bss* COMMON)
        . = ALIGN(4096);
        __user_end = .;
    } :user_data
    . = 0x40000000;                        /* guest IPA 链接地址(物理在 0x50000000) */
    .text : { KEEP(*(.text.boot)) *(.text .text.*) } :text
    .vectors ALIGN(0x800) : { KEEP(*(.vectors)) } :text
    .rodata : { *(.rodata .rodata.*) } :rodata
    .ex_table ALIGN(8) : {
        __ex_table_start = .;
        KEEP(*(.ex_table))
        __ex_table_end = .;
    } :rodata
    .data : { *(.data .data.*) } :data

    /* 站49:eshine_log 模块注册段(linker section 聚合;level 运行时
     * 可改故入 data 段;.user 的 rt_shell.o 选择器不吞本段) */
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
    /* 站二十:次核引导栈一页(入口 asm 驻→首个 rt_sched 切走即换
     * idle1 帧栈;idle1 就地转正仍驻本页)。 */
    /DISCARD/ : { *(.note*) *(.comment) *(.eh_frame*) }
}
