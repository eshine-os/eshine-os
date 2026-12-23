/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef RT_ELF_H
#define RT_ELF_H

/* Shared on-disk layout and address limits for the two static loaders. */
#define RT_ELF_PHMAX     8u
#define RT_ELF_STACK     0x40D00000UL
#define RT_ELF_STACK_LEN 0x20000UL

struct rt_elf_ehdr {
    u8 e_ident[16];
    u16 type, machine;
    u32 version;
    u64 entry, phoff, shoff;
    u32 flags;
    u16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};
struct rt_elf_phdr {
    u32 type, flags;
    u64 offset, vaddr, paddr, filesz, memsz, align;
};

_Static_assert(sizeof(struct rt_elf_ehdr) == 64, "ELF64 header size");
_Static_assert(sizeof(struct rt_elf_phdr) == 56, "ELF64 program header size");

#endif
