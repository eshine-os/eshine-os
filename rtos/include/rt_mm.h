/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef RT_MM_H
#define RT_MM_H

/* Fragment of rtos.h, included in place; not self-contained. */

#define RT_PROC_MAX 4u
#define RT_AS_VMA_MAX 32u

/*
 * FD slots name a reference-counted open description. Closing a slot does not
 * release the connection or OCB pinned by another caller.
 */
#define RT_FD_MAX 8u
#define RT_OPEN_FILE_MAX (RT_PROC_MAX * RT_FD_MAX + RT_POOL_MAX * 2u)

struct rt_open_file {
    u32 refs;
    int coid;
    u32 ocb;
    bool allocated;
    bool opened;
    bool console;              /* bootstrap stdio uses the direct UART path */
};

struct rt_fd {
    struct rt_open_file *file;
    u64 generation;
    bool reserved;
    u32 dircur;
    u32 cloexec;
};

enum { RT_PROC_CREATE, RT_PROC_RUN, RT_PROC_ZOMBIE, RT_PROC_EXITING };

struct rt_vma {
    u64 start, end;
    u32 pool;
    u32 shm_id;
    u32 flags;
    u32 _pad;
};

struct rt_proc {
    u32 used;
    u32 state;
    int pid;
    int parent;
    int exit_code;
    u32 asid;
    u64 *l0, *l1;
    u64 *l2[9];
    struct rt_vma vma[RT_AS_VMA_MAX];
    u32 nvma;
    u64 mmap_next;
    unsigned long fd_lock;
    struct rt_fd fds[RT_FD_MAX];
    u64 sig_hand[RT_SIG_MAX];
    u64 sig_rest[RT_SIG_MAX];
    u64 sig_val[RT_SIG_MAX];
    u32 sig_pending;
    u32 sig_blocked;
    u32 sig_active;
    u32 _pad1;
    u64 sig_saved[34];
    u64 sig_saved_usp;
    struct rt_task *leader;
    u64 brk;
    u64 caps;
    u64 uuid;
    u32 max_fd;
    u32 max_child;
    int pgid;
    int sid;
    u64 sig_altsp;
    u32 sig_altsize;
    u32 sig_retmask;
    u32 sig_suspflag;
    int mpart;
    u32 mpart_pages;
};
typedef struct rt_proc rt_proc_t;

#endif /* RT_MM_H */
