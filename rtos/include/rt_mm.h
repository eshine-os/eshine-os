/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef RT_MM_H
#define RT_MM_H

/* Fragment of rtos.h, included in place; not self-contained. */

#define RT_PROC_MAX 6u
#define RT_PROC_CHILD_MAX 3u
#define RT_AS_VMA_MAX 32u

/*
 * FD slots name a reference-counted open description. Closing a slot does not
 * release the connection or OCB pinned by another caller.
 */
#define RT_FD_MAX 16u
#define RT_OPEN_FILE_MAX (RT_PROC_MAX * RT_FD_MAX + RT_POOL_MAX * 2u)

enum rt_file_kind { RT_FILE_REGULAR, RT_FILE_SOCKET, RT_FILE_UDP };

struct rt_open_file {
    enum rt_file_kind kind;
    u32 refs;
    int coid;
    u32 ocb;
    bool allocated;
    bool opened;
    bool console;              /* bootstrap stdio uses the direct UART path */
    bool is_dir;
    bool append;
    char path[RT_FD_DATA];
};

struct rt_fd {
    struct rt_open_file *file;
    u64 generation;
    bool reserved;
    u32 dircur;
    u32 cloexec;
};

enum { RT_PROC_CREATE, RT_PROC_RUN, RT_PROC_ZOMBIE, RT_PROC_EXITING };

/* One queued real-time signal instance; never coalesced, never heap. */
struct rt_sigq_ent {
    u32 sig;
    u32 code;
    u64 value;
    u32 sender;
    u32 _pad;
};

enum rt_vma_kind { RT_VMA_IMAGE, RT_VMA_ANON, RT_VMA_SHM, RT_VMA_FILE };

struct rt_vma {
    u64 start, end;
    enum rt_vma_kind kind;
    u32 shm_id;
    u32 flags;
    u32 _pad;
};

enum rt_user_table { UBLK_USER, UBLK_MMAP, UBLK_XSPACE, UBLK_COUNT };

struct rt_proc {
    u32 used;
    u32 state;
    /* Set at reservation, detached on parent reap before PID reuse. */
    _Atomic int parent;
    int pid;
    int exit_code;
    bool console_shell;
    bool console_waited; /* session root or exact blocking wait4(pid) */
    bool console_root;
    u32 console_status;
    u64 console_epoch; /* inherited by fork, never sufficient for tty access */
    bool loaded_program; /* native run, distinct from the interactive shell */
    bool clone_child; /* parent expects a 32-bit encoded wait status */
    u32 asid;
    u64 *l0, *l1;
    u64 *l2[UBLK_COUNT];
    struct rt_vma vma[RT_AS_VMA_MAX];
    u32 nvma;
    u64 mmap_next;
    struct {
        long id;
        struct rt_mq *queue;
    } mq[RT_MQ_MAX];
    unsigned long fd_lock;
    struct rt_fd fds[RT_FD_MAX];
    u64 sig_hand[RT_SIG_MAX];
    u64 sig_rest[RT_SIG_MAX];
    u64 sig_val[RT_SIG_MAX];
    u32 sig_flags[RT_SIG_MAX];
    u32 sig_code[RT_SIG_MAX];
    u32 sig_sender[RT_SIG_MAX];
    unsigned long sigq_lock;
    struct rt_sigq_ent sigq[RT_SIGQ_DEPTH];
    u32 sigq_head;
    u32 sigq_cnt;
    u64 sig_uc_va;              /* delivered ucontext VA, 0 = legacy frame */
    u32 sig_pending;
    u32 sig_blocked;
    u32 sig_active;
    u32 leader_exited; /* exit_code holds the original leader status. */
    u64 sig_saved[RT_FRAME_WORDS];
    u64 sig_saved_usp;
    /* Kernel-side build buffer for the SA_SIGINFO user-stack frame. */
    u64 sig_frame_buf[RT_SIGFRAME_BYTES / 8];
    struct rt_task *leader;
    u64 brk;
    u64 caps;
    u64 uuid;
    u32 max_fd;
    u32 max_child;
    u32 umask;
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
