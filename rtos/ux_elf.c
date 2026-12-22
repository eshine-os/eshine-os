/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "ux_internal.h"

/* The linker places this translation unit in the EL0 image. */

struct ux_ehdr {
    u8 e_ident[16];
    u16 type, machine;
    u32 version;
    u64 entry, phoff, shoff;
    u32 flags;
    u16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};
struct ux_phdr {
    u32 type, flags;
    u64 offset, vaddr, paddr, filesz, memsz, align;
};
struct ux_shdr {
    u32 name, type;
    u64 flags, addr, offset, size;
    u32 link, info;
    u64 addralign, entsize;
};

static struct ux_phdr ux_phs[8];

#define UX_STACK_HINT 0x40D00000UL
#define UX_STACK_LEN  0x20000UL

static int ux_read_n(long fd, u8 *dst, u32 n)
{
    while (n) {
        u32 want = n > 64 ? 64 : n;
        long r = ux_sys3(ES_NR_fdread, fd, (long)dst, (long)want);

        if (r <= 0 || (u64)r > want)
            return -1;
        dst += r;
        n -= (u32)r;
    }
    return 0;
}

static void __attribute__((noinline)) ux_write_block(u64 sp, int argc,
                                              const u64 *argvp, u64 randp,
                                              u64 entry, u32 phnum)
{
    u64 *blk = (u64 *)(unsigned long)sp;
    u32 i;

    blk[0] = (u64)argc;
    for (i = 0; i < (u32)argc; i++)
        blk[1 + i] = argvp[i];
    blk[1 + argc] = 0;
    blk[2 + argc] = 0;
    blk[3 + argc] = 3;  blk[4 + argc] = (u64)(unsigned long)ux_phs;
    blk[5 + argc] = 4;  blk[6 + argc] = 56;
    blk[7 + argc] = 5;  blk[8 + argc] = phnum;
    blk[9 + argc] = 6;  blk[10 + argc] = 4096;
    blk[11 + argc] = 9; blk[12 + argc] = entry;
    blk[13 + argc] = 25; blk[14 + argc] = randp;
    blk[15 + argc] = 23; blk[16 + argc] = 0;
    blk[17 + argc] = 0; blk[18 + argc] = 0;
}

static int ux_legacy_split(long fd, const struct ux_ehdr *eh,
                           u64 base, u64 end, u64 *split)
{
    u64 exec_end = base;

    if (eh->shentsize != sizeof(struct ux_shdr) || !eh->shnum ||
        eh->shnum > 256 || eh->shoff > 0xffffffffUL -
                                      eh->shnum * sizeof(struct ux_shdr) ||
        ux_sys3(ES_NR_lseek, fd, (long)eh->shoff, 0) < 0)
        return -1;
    *split = end;
    for (u32 i = 0; i < eh->shnum; i++) {
        struct ux_shdr sh;

        if (ux_read_n(fd, (u8 *)&sh, sizeof(sh)) < 0)
            return -1;
        if (!(sh.flags & 2) || !sh.size || sh.addr < base || sh.addr >= end)
            continue;
        if (sh.size > end - sh.addr)
            return -1;
        if ((sh.flags & 1) && (sh.addr & ~4095UL) < *split)
            *split = sh.addr & ~4095UL;
        if ((sh.flags & 4) && sh.addr + sh.size > exec_end)
            exec_end = sh.addr + sh.size;
    }
    return exec_end > base && exec_end <= *split ? 0 : -1;
}

/* The probe runs after exec_setup on the new stack. Its single argument
 * is the initial SP. Keep the samples off the serial console. */
static long probe_fd;

static void ux_random_entry(const u64 *stack)
{
    if (stack[0] == 1 && !stack[2] && !stack[3]) {
        for (u32 i = 4; i < 20 && stack[i]; i += 2) {
            if (stack[i] == 25) {
                long n = ux_sys3(ES_NR_fdwrite, probe_fd, (long)stack[i + 1], 16);

                ux_sys1(ES_NR_exit, n == 16 ? 0 : 1);
            }
        }
    }
    ux_sys1(ES_NR_exit, 1);
}

void ux_exec(const char *path, int argc, char *const *argv, long probe)
{
    struct ux_ehdr eh;
    struct load_range {
        u64 base, end, split;
        long prot;
    } ranges[8];
    u32 loads = 0;
    bool entry_ok = false;
    u64 stk, top, sp, randp, argvp[UX_ARGC_MAX];
    u32 i, n;
    long fd;

    fd = ux_sys1(ES_NR_fdopen, (long)path);
    if (fd < 0) {
        ux_puts("run: open failed\n");
        goto fail;
    }
    if (ux_read_n(fd, (u8 *)&eh, sizeof(eh)) < 0 ||
        eh.e_ident[0] != 0x7f || eh.e_ident[1] != 'E' ||
        eh.e_ident[2] != 'L' || eh.e_ident[3] != 'F' ||
        eh.e_ident[4] != 2 || eh.e_ident[5] != 1 || eh.version != 1 ||
        eh.ehsize != sizeof(eh) || (eh.entry & 3) || eh.machine != 0xb7 || eh.type != 2) {
        ux_puts("run: bad elf\n");
        goto fail;
    }
    if (eh.phnum < 1 || eh.phnum > 8 || eh.phentsize != sizeof(struct ux_phdr) ||
        eh.phoff > 0xffffffffUL - eh.phnum * sizeof(struct ux_phdr)) {
        ux_puts("run: bad phdrs\n");
        goto fail;
    }
    if (ux_sys3(ES_NR_lseek, fd, (long)(u32)eh.phoff, 0) < 0) {
        ux_puts("run: seek phoff failed\n");
        goto fail;
    }
    for (i = 0; i < eh.phnum; i++) {
        if (ux_read_n(fd, (u8 *)&ux_phs[i], sizeof(ux_phs[0])) < 0) {
            ux_puts("run: phdr read failed\n");
            goto fail;
        }
    }
    for (i = 0; i < eh.phnum; i++) {
        struct ux_phdr *ph = &ux_phs[i];
        u64 base, end, split;
        long prot = UX_PROT_READ;

        if (ph->type != 1)
            continue;
        if (!ph->memsz && !ph->filesz)
            continue;
        if (ph->vaddr < 0x40C00000UL || ph->vaddr >= 0x40E00000UL ||
            ph->memsz > 0x40E00000UL - ph->vaddr || ph->filesz > ph->memsz ||
            ph->offset > 0xffffffffUL - ph->filesz)
            goto fail;
        base = ph->vaddr & ~4095UL;
        end = (ph->vaddr + ph->memsz + 4095) & ~4095UL;
        if (base < UX_STACK_HINT + UX_STACK_LEN && end > UX_STACK_HINT)
            goto fail;
        for (u32 j = 0; j < loads; j++)
            if (base < ranges[j].end && end > ranges[j].base)
                goto fail;
        split = end;
        if (ph->flags & 1) {
            prot |= UX_PROT_EXEC;
            if ((ph->flags & 2) && ux_legacy_split(fd, &eh, base, end, &split) < 0) {
                ux_puts("run: ELF code and writable data share a page\n");
                goto fail;
            }
        } else if (ph->flags & 2) {
            prot |= UX_PROT_WRITE;
        }
        if ((prot & UX_PROT_EXEC) && eh.entry >= ph->vaddr &&
            eh.entry < split && eh.entry - ph->vaddr < ph->filesz)
            entry_ok = true;
        ranges[loads++] = (struct load_range){ base, end, split, prot };
    }
    if (!entry_ok)
        goto fail;

    /* No mappings are created until the entire load plan is valid. */
    u32 next = 0;
    for (i = 0; i < eh.phnum; i++) {
        const struct ux_phdr *ph = &ux_phs[i];

        if (ph->type != 1 || !ph->memsz)
            continue;
        const struct load_range *r = &ranges[next++];
        u64 base = r->base, end = r->end, split = r->split;
        u64 pglen = end - base;
        long prot = r->prot;
        const long rw = UX_PROT_READ | UX_PROT_WRITE;

        if ((u64)ux_sys3(ES_NR_mmap, (long)base, (long)(split - base), rw) != base ||
            (split < end && (u64)ux_sys3(ES_NR_mmap, (long)split,
                                      (long)(end - split), rw) != split)) {
            ux_puts("run: mmap miss\n");
            goto fail;
        }
        /*
         * Fault in each page from EL0 before the kernel copies segment data.
         * The demand pager handles user faults only.
         */
        {
            u8 *pg = (u8 *)(unsigned long)(ph->vaddr & ~4095ULL);
            u64 k;

            for (k = 0; k < pglen; k += 4096)
                pg[k] = 0;
        }
        if (ph->filesz) {
            if (ux_sys3(ES_NR_lseek, fd, (long)(u32)ph->offset, 0) < 0 ||
                ux_read_n(fd, (u8 *)ph->vaddr, (u32)ph->filesz) < 0) {
                ux_puts("run: seg copy failed\n");
                goto fail;
            }
        }
        if (!(prot & UX_PROT_WRITE) &&
            ux_sys3(UX_NR_MPROTECT, (long)base, (long)(split - base), prot) < 0) {
            ux_puts("run: segment protection failed\n");
            goto fail;
        }
    }
    ux_sys1(ES_NR_fdclose, fd);
    stk = (u64)ux_sys3(ES_NR_mmap, (long)UX_STACK_HINT, (long)UX_STACK_LEN,
                    UX_PROT_READ | UX_PROT_WRITE);
    if (stk != UX_STACK_HINT) {
        ux_puts("run: stack mmap miss\n");
        goto fail;
    }
    {
        u8 *pg = (u8 *)(unsigned long)stk;
        u64 k;

        for (k = 0; k < UX_STACK_LEN; k += 4096)
            pg[k] = 0;
    }
    top = stk + UX_STACK_LEN;
    {
        int a;

        if (argc < 1)
            argc = 1;
        if ((u32)argc > UX_ARGC_MAX)
            argc = UX_ARGC_MAX;
        for (a = argc - 1; a >= 0; a--) {
            const char *ss = argv && argv[a] ? argv[a] : path;

            for (n = 0; ss[n]; n++)
                ;
            n++;
            top -= n;
            argvp[a] = top;
            for (i = 0; i < n; i++)
                ((u8 *)(unsigned long)top)[i] = ss[i];
        }
        top &= ~15UL;
    }
    top -= 16;
    randp = top;
    if (ux_sys3(ES_NR_getrandom, (long)randp, 16, 0) != 16) {
        ux_puts("run: AT_RANDOM failed\n");
        goto fail;
    }
    top &= ~15UL;
    sp = (top - 8 * (u64)(1 + (u32)argc + 2 + 20)) & ~15UL;
    ux_write_block(sp, argc, argvp, randp, eh.entry, eh.phnum);
    if (probe >= 0) {
        probe_fd = probe;
        ux_sys3(ES_NR_exec_setup, (long)ux_random_entry, (long)sp, (long)sp);
    } else {
        ux_sys3(ES_NR_exec_setup, (long)eh.entry, (long)sp, 0);
    }
    ux_puts("run: exec returned?!\n");
fail:
    ux_sys1(ES_NR_exit, 1);
}

long ux_spawn_exec(const char *path, int argc, char *const *argv)
{
    long pid = ux_sys0(ES_NR_fork);

    if (pid == (long)RT_FORK_MAGIC)
        ux_exec(path, argc, argv, -1);
    return pid;
}
