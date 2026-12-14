/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
/* eshine-rtos 用户窗链接脚本(mmap 窗 0x40C00000..0x40E00000):
 * 静态 musl hello 落窗内,hint-mmap 直挂。
 *
 * 首个 PT_LOAD 包含 ELF 头和程序头，供 VM2 Linux 通过 AT_PHDR
 * 向 musl 提供程序头表。可写数据从独立的 4 KiB 页开始。
 * init_array 符号显式供(musl 弱引用,零长度也成立)。 */
OUTPUT_FORMAT(elf64-littleaarch64)
OUTPUT_ARCH(aarch64)
ENTRY(_start)

PHDRS
{
  text PT_LOAD FILEHDR PHDRS FLAGS(5);
  data PT_LOAD FLAGS(6);
}

SECTIONS
{
  . = 0x40C00000 + SIZEOF_HEADERS;
  .text   : { *(.text .text.*) } :text
  .init   : { KEEP(*(.init)) } :text
  .fini   : { KEEP(*(.fini)) } :text
  .rodata : { *(.rodata .rodata.*) *(.eh_frame .eh_frame.*) } :text
  . = ALIGN(0x1000);
  .data : {
    *(.data .data.*)
    . = ALIGN(8);
    __init_array_start = .;
    KEEP(*(.init_array .init_array.*))
    __init_array_end = .;
  } :data
  .got : { *(.got) } :data
  .got.plt : { *(.got.plt) } :data
  .fini_array : { KEEP(*(.fini_array .fini_array.*)) } :data
  .bss : { *(.bss .bss.*) *(COMMON) . = ALIGN(16); } :data
  /DISCARD/ : { *(.comment) *(.note*) }
}
