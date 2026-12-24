/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "sys_internal.h"
#include "include/rt_exec.h"

/* Static, native ELF64 only. Keep staging data off the 4 KiB kernel stack. */
#define EXEC_VECTOR_MAX 32u
#define EXEC_STACK_TOP (RT_ELF_STACK + RT_ELF_STACK_LEN)
#define EXEC_ARG_BASE  (EXEC_STACK_TOP - AS_PAGE)
#define PT_LOAD 1u
#define PT_DYNAMIC 2u
#define PT_INTERP 3u
#define PF_X 1u
#define PF_W 2u
#define PF_R 4u

struct exec_work {
    struct rt_exec_image image;
    struct rt_elf_ehdr eh;
    struct rt_elf_phdr ph[RT_ELF_PHMAX];
};

_Static_assert(sizeof(struct exec_work) <= AS_PAGE, "exec workspace");
_Static_assert(AS_BLOCK / AS_PAGE * sizeof(u64) == AS_PAGE, "page vector");
_Static_assert(RT_ELF_PHMAX + 1 <= RT_AS_VMA_MAX, "exec VMA capacity");

static int copy_string(char *dst, u64 src, u32 room, int too_long)
{
    for (u32 i = 0; i < room; i++) {
        if (sys_copy_from_user_checked(dst + i, (const void *)(src + i), 1))
            return -ES_EFAULT;
        if (!dst[i])
            return (int)i + 1;
    }
    return -too_long;
}

static int copy_vector(u64 src, u64 *ptrs, char *page, u32 *used)
{
    if (!src)
        return 0;
    for (u32 i = 0; ; i++) {
        u64 str;
        int len;

        if (sys_copy_from_user_checked(&str, (void *)(src + i * sizeof(str)),
                                       sizeof(str)))
            return -ES_EFAULT;
        if (!str)
            return (int)i;
        if (i == EXEC_VECTOR_MAX)
            return -ES_E2BIG;
        ptrs[i] = EXEC_ARG_BASE + *used;
        len = copy_string(page + *used, str, AS_PAGE - *used, ES_E2BIG);
        if (len < 0)
            return len;
        *used += (u32)len;
    }
}

static int reserve_range(struct rt_exec_image *image, u64 start, u64 end,
                         u32 prot)
{
    if (start < RT_EXEC_BASE || start >= end || end > RT_EXEC_END ||
        ((start | end) & (AS_PAGE - 1)) ||
        !sys_mmap_prot_ok(prot) || image->count == RT_ELF_PHMAX + 1)
        return -ES_ENOEXEC;
    for (u64 va = start; va < end; va += AS_PAGE) {
        u64 *pg = &image->pages[rt_exec_index(va)];

        if (*pg)
            return -ES_ENOEXEC;
        *pg = rt_as_page_alloc();
        if (!*pg)
            return -ES_ENOMEM;
        fd_zero((void *)*pg, AS_PAGE);
        image->npages++;
    }
    image->ranges[image->count].start = start;
    image->ranges[image->count].end = end;
    image->ranges[image->count++].prot = prot;
    return 0;
}

static int read_exact(int fd, void *dst, u32 len)
{
    char *out = dst;

    while (len) {
        long n = rt_fd_read(rt_cur->proc, fd, out, len);

        if (n < 0)
            return (int)n;
        if (!n || (u64)n > len)
            return -ES_ENOEXEC;
        len -= (u32)n;
        out += n;
    }
    return 0;
}

static int load_segment(struct rt_exec_image *image, int fd,
                        const struct rt_elf_phdr *ph, u32 size)
{
    u64 va = ph->vaddr, len = ph->filesz;
    u32 prot = ES_PROT_READ;
    int rc;

    if (va < RT_EXEC_BASE || va >= RT_EXEC_END || ph->memsz > RT_EXEC_END - va ||
        len > ph->memsz || ph->offset > size || len > size - ph->offset ||
        !(ph->flags & PF_R) || ((va ^ ph->offset) & (AS_PAGE - 1)) ||
        (ph->align > 1 && ((ph->align & (ph->align - 1)) ||
                           ((va ^ ph->offset) & (ph->align - 1)))))
        return -ES_ENOEXEC;
    if (ph->flags & PF_W)
        prot |= ES_PROT_WRITE;
    if (ph->flags & PF_X)
        prot |= ES_PROT_EXEC;
    rc = reserve_range(image, va & ~(AS_PAGE - 1),
                       (va + ph->memsz + AS_PAGE - 1) & ~(AS_PAGE - 1), prot);
    if (rc || !len)
        return rc;
    if (rt_fd_seek(rt_cur->proc, fd, (u32)ph->offset) != (long)ph->offset)
        return -ES_ENOEXEC;
    while (len) {
        u32 off = va & (AS_PAGE - 1);
        u32 n = len < AS_PAGE - off ? (u32)len : AS_PAGE - off;
        u64 pg = image->pages[rt_exec_index(va)];

        rc = read_exact(fd, (void *)(pg + off), n);
        if (rc)
            return rc;
        va += n;
        len -= n;
    }
    return 0;
}

static int load_elf(struct exec_work *w, int fd, u32 size)
{
    struct rt_elf_ehdr *e = &w->eh;
    bool executable = false;
    int rc = read_exact(fd, e, sizeof(*e));

    if (rc)
        return rc;
    if (e->e_ident[0] != 0x7f || e->e_ident[1] != 'E' ||
        e->e_ident[2] != 'L' || e->e_ident[3] != 'F' ||
        e->e_ident[4] != 2 || e->e_ident[5] != 1 || e->e_ident[6] != 1 ||
        e->version != 1 || e->type != 2 || e->machine != 0xb7 ||
        e->ehsize != sizeof(*e) || (e->entry & 3) ||
        !e->phnum || e->phnum > RT_ELF_PHMAX ||
        e->phentsize != sizeof(w->ph[0]) || e->phoff > size ||
        e->phnum * sizeof(w->ph[0]) > size - e->phoff)
        return -ES_ENOEXEC;
    if (rt_fd_seek(rt_cur->proc, fd, (u32)e->phoff) != (long)e->phoff)
        return -ES_ENOEXEC;
    rc = read_exact(fd, w->ph, e->phnum * sizeof(w->ph[0]));
    if (rc)
        return rc;
    for (u32 i = 0; i < e->phnum; i++) {
        const struct rt_elf_phdr *ph = &w->ph[i];

        if (ph->type == PT_INTERP || ph->type == PT_DYNAMIC)
            return -ES_ENOEXEC;
        if (ph->type != PT_LOAD || (!ph->memsz && !ph->filesz))
            continue;
        rc = load_segment(&w->image, fd, ph, size);
        if (rc)
            return rc;
        if ((ph->flags & PF_X) && e->entry >= ph->vaddr &&
            e->entry - ph->vaddr + 4 <= ph->filesz)
            executable = true;
    }
    return executable ? 0 : -ES_ENOEXEC;
}

/* The top page holds the complete initial stack. Reserve the largest
 * possible vector prefix so all copies use their final user addresses. */
static int build_stack(struct exec_work *w, u64 argv, u64 envp)
{
    char *page = (char *)w->image.pages[rt_exec_index(EXEC_ARG_BASE)];
    u64 *v = (u64 *)page;
    enum { VECTOR_WORDS = 1 + 2 * (EXEC_VECTOR_MAX + 1) };
    u32 phbytes = w->eh.phnum * sizeof(w->ph[0]);
    u32 used;
    int argc, envc;
    u64 aux[][2] = {
        {3, 0},                     /* AT_PHDR */
        {4, sizeof(w->ph[0])},      /* AT_PHENT */
        {5, w->eh.phnum},           /* AT_PHNUM */
        {6, AS_PAGE},               /* AT_PAGESZ */
        {9, w->eh.entry},           /* AT_ENTRY */
        {23, 0},                    /* AT_SECURE */
        {25, 0},                    /* AT_RANDOM */
        {0, 0},
    };

    used = VECTOR_WORDS * sizeof(u64) + sizeof(aux);
    aux[0][1] = EXEC_ARG_BASE + used;
    for (u32 i = 0; i < phbytes; i++)
        page[used++] = ((char *)w->ph)[i];
    aux[6][1] = EXEC_ARG_BASE + used;
    rt_rng_fill(page + used, 16);
    used += 16;
    argc = copy_vector(argv, v + 1, page, &used);
    if (argc < 0)
        return argc;
    if (!argc) {
        v[1] = EXEC_ARG_BASE + used++;
        argc = 1;
    }
    v[0] = (u64)argc;
    v += argc + 2; /* zero-filled argv terminator */
    envc = copy_vector(envp, v, page, &used);
    if (envc < 0)
        return envc;
    v += envc + 1;
    for (u32 i = 0; i < sizeof(aux) / sizeof(aux[0]); i++) {
        *v++ = aux[i][0];
        *v++ = aux[i][1];
    }
    return 0;
}

static void exec_reset(struct rt_proc *p)
{
    rt_task_t *t = rt_cur;

    rt_fd_close_exec(p);
    sys_ptimer_exit_all(p);
    for (u32 i = 0; i < RT_SIG_MAX; i++) {
        p->sig_hand[i] = 0;
        p->sig_rest[i] = 0;
        p->sig_flags[i] = 0;
    }
    p->sig_active = p->sig_suspflag = 0;
    p->sig_altsp = p->sig_altsize = p->sig_uc_va = 0;
    t->ctid = 0;
    rt_fp_drop_task(t);
    fd_zero(t->q, sizeof(t->q));
    t->fpcr = t->fpsr = 0;
    t->tpidr_el0 = 0;
    __asm__ volatile("msr tpidr_el0, xzr\n\t"
                     "mrs x9, cpacr_el1\n\t"
                     "bic x9, x9, #0x300000\n\t"
                     "msr cpacr_el1, x9\n\tisb" ::: "x9", "memory");
}

long sys_execve(u64 *frame)
{
    struct rt_proc *p = rt_cur->proc;
    struct exec_work *w;
    char path[RT_NAME_PATH] = {0};
    u32 mode, size;
    int fd, rc;
    const u64 required = CAP_MM | CAP_VFS;

    if (!p || (p->caps & required) != required)
        return -ES_EPERM;
    if (!rt_thr_single_leader(p))
        return -ES_EAGAIN;
    rc = copy_string(path, FR(0), RT_FD_DATA, ES_ENAMETOOLONG);
    if (rc < 0)
        return rc;
    if (!path[0])
        return -ES_ENOENT;
    sys_kpath_norm(path);
    if (path[RT_FD_DATA - 1])
        return -ES_ENAMETOOLONG;
    rc = rt_fd_fstatat(p, path, &mode, &size);
    if (rc < 0)
        return rc;
    if ((mode & 0xf000) != 0x8000)
        return -ES_EACCES;
    fd = rt_fd_open(p, path);
    if (fd < 0)
        return fd;
    w = (void *)rt_as_page_alloc();
    if (!w) {
        rt_fd_close(p, fd);
        return -ES_ENOMEM;
    }
    fd_zero(w, sizeof(*w));
    w->image.pages = (void *)rt_as_page_alloc();
    if (!w->image.pages) {
        rt_fd_close(p, fd);
        rt_as_page_free((u64)w);
        return -ES_ENOMEM;
    }
    fd_zero(w->image.pages, AS_PAGE);
    rc = reserve_range(&w->image, RT_ELF_STACK, EXEC_STACK_TOP,
                       ES_PROT_READ | ES_PROT_WRITE);
    if (!rc)
        rc = load_elf(w, fd, size);
    rt_fd_close(p, fd);
    if (!rc)
        rc = build_stack(w, FR(1), FR(2));
    if (!rc)
        rc = rt_as_exec_install(p, &w->image);
    if (!rc) {
        exec_reset(p);
        p->console_status &= ~RT_CONSOLE_NOEXEC;
        sys_exec_setup_impl(frame, w->eh.entry, EXEC_ARG_BASE, 0, 0, 0, 0);
    } else {
        for (u32 i = 0; i < AS_BLOCK / AS_PAGE; i++)
            if (w->image.pages[i])
                rt_as_page_free(w->image.pages[i]);
    }
    rt_as_page_free((u64)w->image.pages);
    rt_as_page_free((u64)w);
    return rc;
}
