/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
/* Link user programs inside the RTOS mmap window. */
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
  /* RT_EXEC_BASE through RT_EXEC_END (one 2 MiB block). */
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
  ASSERT(. <= 0x40E00000, "EL0 image exceeds RT_EXEC_END")
  /DISCARD/ : { *(.comment) *(.note*) }
}
