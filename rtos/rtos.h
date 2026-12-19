/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef RTOS_H
#define RTOS_H

#include <stdbool.h>

typedef unsigned long long u64;
typedef long long s64;
typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;

#ifndef NULL
#define NULL ((void *)0)
#endif

#define RT_NPRIO     32u
#define RT_POOL_MAX  20u
#define RT_NCPU      2u
#define RT_SLICE     4u
#define RT_HZ        100u

#define RT_RX_BIT    0x0001u
#define RT_SIG_BIT    0x0008u
#define RT_PROC_BIT  0x0004u

#define RT_READY  0u
#define RT_RUN    1u
#define RT_SLEEP  2u
#define RT_BLOCK  3u
#define RT_DEAD   4u
#define RT_FREE   5u   /* BSS zero means RT_READY. */
#define RT_CREATING 6u

struct rt_task {
    u64 sp;
    void (*entry)(void *arg);
    void *arg;
    u32 prio;
    u32 state;
    u32 wait_mask;
    u64 wake_tick;
    u32 slice_left;
    struct rt_task *next;
    struct rt_task *wq_next;
    char name[12];
    u32 base_prio;
    /* Keep the FP save area in sync with rt_fp.c. */
    u64 q[64] __attribute__((aligned(16)));
    u64 fpcr;
    u64 fpsr;
    u32 cpu;
    u64 pend_deadline;
    struct rt_task **pend_qh;
    struct rt_task **pend_qt;
    struct rt_task *pend_owner;
    u32 timed_out;
    u32 low_warned;
    /* User SP lives outside the exception frame. */
    u64 usp;
    u64 ksp;
    u32 el0;
    u32 _pad0;
    u64 ttbr;
    struct rt_proc *proc;
    struct rt_proc *fut_proc;
    u64 fut_va;
    u32 fut_woken;
    u32 sig_intr;
    u64 tpidr_el0;
    u64 ctid;
    u64 tid;
    u32 sig_pending;
    u32 wait_src;
    u64 sig_val;
    u32 cpart;
    /* lookup and optional open/accept result */
    struct rt_open_file *fd_pins[2];
    struct rt_mutex *pend_mutex;     /* only while linked on a PI wait queue */
    /* per-thread robust futex list (0 = unset) */
    u64 robust_head;
    u32 robust_len;
};
typedef struct rt_task rt_task_t;
_Static_assert(__builtin_offsetof(rt_task_t, usp) == 672, "RT_TASK_USP=672");
_Static_assert(__builtin_offsetof(rt_task_t, ksp) == 680, "RT_TASK_KSP=680");
_Static_assert(__builtin_offsetof(rt_task_t, el0) == 688, "RT_TASK_EL0=688");
_Static_assert(__builtin_offsetof(rt_task_t, ttbr) == 696, "RT_TASK_TTBR=696");
_Static_assert(__builtin_offsetof(rt_task_t, tpidr_el0) == 736, "RT_TASK_TPIDR=736");
_Static_assert(__builtin_offsetof(rt_task_t, ctid) == 744, "RT_TASK_CTID=744");
_Static_assert(__builtin_offsetof(rt_task_t, tid) == 752, "RT_TASK_TID=752");
_Static_assert(__builtin_offsetof(rt_task_t, sig_pending) == 760,
               "RT_TASK_SIGPEND=760");
_Static_assert(__builtin_offsetof(rt_task_t, sig_val) == 768,
               "RT_TASK_SIGVAL=768");

_Static_assert(__builtin_offsetof(rt_task_t, q) == 96, "RT_TASK_Q=96");
_Static_assert(__builtin_offsetof(rt_task_t, fpcr) == 608, "RT_TASK_FPCR=608");

extern rt_task_t *volatile rt_cur_arr[RT_NCPU];
extern volatile u64 rt_ticks;

static inline u32 rt_cpu_id(void)
{
    u64 v;

    __asm__ volatile("mrs %0, tpidr_el1" : "=r"(v));
    return (u32)v;
}

#define rt_cur (rt_cur_arr[rt_cpu_id()])

static inline char *rt_cur_sp(void)
{
    char *p;

    __asm__ volatile("mov %0, sp" : "=r"(p));
    return p;
}

rt_task_t *rt_task_create(const char *name, void (*entry)(void *),
                          void *arg, u32 prio);
rt_task_t *rt_task_create_cpu(const char *name, void (*entry)(void *),
                             void *arg, u32 prio, u32 cpu);
void rt_task_exit(void) __attribute__((noreturn));
void rt_sleep_ticks(u64 n);
void rt_block_rx(void);
const char *rt_state_name(u32 s);

rt_task_t *rt_task_prepare_el0(const char *name, void (*entry)(void *),
                               void *arg, u32 prio, void *ustack_top);
void rt_task_cancel_prepared(rt_task_t *task);
rt_task_t *rt_task_create_el0(const char *name, void (*entry)(void *),
                              void *arg, u32 prio, void *ustack_top);
void rt_syscall_dispatch(u64 *frame);
void rt_syscall_init(void);
void rt_el0_fault(u64 *frame);
u64  rt_pid_of(rt_task_t *t);
void rt_mm0_init(void);
extern u64 rt_el0_tramp[RT_NCPU][4];
extern char rt_shell_ustack[16384];

#define ES_NR_read        63
#define ES_NR_write       64
#define ES_NR_getpid      172
#define ES_NR_sysinfo     512
#define ES_NR_hvc         513
#define ES_NR_demo        514
#define ES_NR_MAX         600
#define ES_ENOSYS         38
#define ES_ERESTARTSYS    (-512)
#define ES_EINVAL         22

#define ES_NR_exit        93
#define ES_NR_munmap      215
#define ES_NR_mmap        222
#define ES_NR_wait4       260
#define ES_NR_fork        520
#define ES_NR_exec_setup  521
#define RT_FORK_MAGIC     0x464B4348ULL

#define ES_NR_ch_create    530
#define ES_NR_ch_destroy   531
#define ES_NR_name_attach  532
#define ES_NR_name_detach  533
#define ES_NR_name_open    534
#define ES_NR_conn_detach  535
#define ES_NR_msg_send     536
#define ES_NR_msg_recv     537
#define ES_NR_msg_reply    538
#define ES_NR_msg_pulse    539
#define RT_CHF_UNBLOCK     1u
#define RT_PULSE_UNBLOCK   (-1)

#define ES_NR_fdopen      550
#define ES_NR_fdclose     551
#define ES_NR_fdread      552
#define ES_NR_fdwrite     553

#define ES_NR_fdcreate    554
#define ES_NR_fdunlink    555
#define ES_NR_fddir       556
#define ES_NR_shm_create  560
#define ES_NR_shm_attach  561
#define ES_NR_shm_detach   562
#define ES_NR_shm_destroy  563
#define RT_SHM_MAX         8
#define RT_SHM_SEG_PAGES   16
#define RT_XSPACE_BASE     0x41000000UL
#define RT_XSPACE_SPAN     (RT_SHM_SEG_PAGES * 4096UL)

#define RT_FDOP_OPEN    1u
#define RT_FDOP_READ    2u
#define RT_FDOP_WRITE   3u
#define RT_FDOP_CLOSE   4u
#define RT_FDOP_DUP     5u
#define RT_FDOP_SEEK    6u
#define RT_FDOP_CREATE  7u
#define RT_FDOP_UNLINK  8u
#define RT_FDOP_READDIR 9u
#define RT_FDOP_STAT   10u
#define RT_FDOP_POLL   11u
#define RT_FDOP_SOCKET 12u
#define RT_FDOP_BIND   13u
#define RT_FDOP_LISTEN 14u
#define RT_FDOP_ACCEPT 15u
#define RT_FDOP_CONNECT 16u
#define RT_FDOP_SHUTDOWN 17u

/* Private VM0/VM2 IPv4 UDP socket operations in the socket server. */
#define RT_FDOP_UDP_OPEN 18u
#define RT_FDOP_UDP_SEND 19u
#define RT_FDOP_UDP_RECV 20u
#define RT_UDP_OCB      0x10000u
#define RT_UDP_SEND_LOCAL (1u << 16)

enum { RT_WSRC_NONE = 0, RT_WSRC_RX, RT_WSRC_SEM, RT_WSRC_MUT,
       RT_WSRC_FUTX, RT_WSRC_MSG, RT_WSRC_SLEEP };

#define RT_FD_DATA      44u
#define RT_FD_RDATA     64u
struct rt_fdreq {
    u32 op;
    u32 a;
    u32 ocb;
    u32 rsv;
    char data[RT_FD_DATA];
};

#define ES_NR_mq_open      570
#define ES_NR_mq_send      571
#define ES_NR_mq_receive   572
#define ES_NR_mq_close     573
#define ES_NR_mq_unlink    574
#define ES_NR_msg_read     575
#define ES_NR_pipe         576
#define RT_MQ_MAX          8
#define RT_MQ_DEPTH        8
#define RT_MSG_LONG        1024u
#define RT_MSGLONG_MAX     8u

#define ES_NR_futex         98
#define ES_NR_kill         129
#define ES_NR_rt_sigaction 134
#define ES_NR_rt_sigreturn 139
#define RT_SIG_MAX          32u
#define RT_FUTEX_WAIT       0
#define RT_FUTEX_PRIVATE_FLAG 128u
#define RT_FUTEX_WAIT_BITSET  9u
#define RT_FUTEX_WAKE       1

#define ES_NR_ioctl         29
#define ES_NR_lseek         62
#define ES_NR_readv         65
#define ES_NR_writev        66
#define ES_NR_exit_group    94
#define ES_NR_set_tid_address 96
#define ES_NR_rt_sigprocmask 135
#define ES_NR_rt_sigtimedwait 137
#define ES_NR_rt_sigqueueinfo 138
#define ES_NR_gettid         178
#define ES_NR_clone          220

#define ES_NR_dup3           24
#define ES_NR_fcntl          25
#define ES_NR_openat         56
#define ES_NR_close          57
#define ES_NR_getdents64     61
#define ES_NR_newfstatat     79
#define ES_NR_setuid         105
#define ES_NR_setgid         106
#define ES_NR_clock_gettime  113
#define ES_NR_clock_getres   114
#define ES_NR_nanosleep      101
#define ES_NR_gettimeofday   169
#define ES_NR_getuid         174
#define ES_NR_geteuid        175
#define ES_NR_getgid         176
#define ES_NR_getegid        177
#define ES_NR_brk            214
#define ES_NR_getrandom      278
#define RT_BOOT_EPOCH_NS  1793491200000000000ULL

#define ES_NR_cap_drop   580
#define ES_NR_cap_get    581
#define ES_NR_uuid_get   582
#define ES_NR_rlimit_self 583
#define ES_NR_socket      198
#define ES_NR_bind        200
#define ES_NR_listen      201
#define ES_NR_accept      202
#define ES_NR_connect     203
#define ES_NR_sendto      206
#define ES_NR_recvfrom    207
#define ES_NR_shutdown    210
#define ES_EAFNOSUPPORT  97
#define ES_EPIPE         32
#define ES_EPFNOSUPPORT  96
#define ES_EPROTONOSUPPORT 93
#define ES_ENOENT         2
#define ES_EAGAIN        11
#define ES_ETIMEDOUT    110
#define ES_EBADF          9
#define ES_ENOMEM        12
#define ES_ENOTSOCK      88
#define ES_EWOULDBLOCK ES_EAGAIN
#define ES_ENOTCONN    107
#define ES_EFAULT        14
#define ES_ENAMETOOLONG  36
#define ES_EPERM          1
#define CAP_VFS    0x1ULL
#define CAP_SPAWN  0x2ULL
#define CAP_KILL   0x4ULL
#define CAP_MM     0x8ULL
#define CAP_ALL    0xFULL

#define ES_NR_set_robust_list  99
#define ES_NR_get_robust_list  100
#define ES_NR_ppoll            73
#define ES_NR_timer_create     107
#define ES_NR_timer_gettime    108
#define ES_NR_timer_getoverrun 109
#define ES_NR_timer_settime    110
#define ES_NR_timer_delete     111
#define ES_NR_getitimer        102
#define ES_NR_setitimer        103
#define ES_NR_sched_setparam   118
#define ES_NR_sched_setscheduler 119
#define ES_NR_sched_getscheduler 120
#define ES_NR_sched_getparam   121
#define ES_NR_sched_setaffinity 122
#define ES_NR_sched_getaffinity 123
#define ES_NR_sched_yield      124
#define ES_NR_sched_get_priority_max 125
#define ES_NR_sched_get_priority_min 126
#define ES_NR_sched_rr_get_interval 127
#define ES_NR_restart_syscall  128
#define ES_NR_sigaltstack      132
#define ES_NR_rt_sigsuspend    133
#define ES_NR_rt_sigpending    136
#define ES_NR_rt_sigtimedwait  137
#define ES_NR_setpriority      140
#define ES_NR_getpriority      141
#define ES_NR_setpgid          154
#define ES_NR_getpgid          155
#define ES_NR_getsid           156
#define ES_NR_setsid           157
#define ES_NR_getcpu           168
#define ES_NR_uname            160
#define SCHED_OTHER  0
#define SCHED_FIFO   1
#define FD_CLOEXEC   1

enum {
    RT_U_SELFTEST = 1, RT_U_PS, RT_U_SPAWN, RT_U_FP, RT_U_SEMDEMO,
    RT_U_MUTEXDEMO, RT_U_PIDEMO, RT_U_FPDUAL, RT_U_EVENTDEMO,
    RT_U_QUEUEDEMO, RT_U_SMPDEMO, RT_U_IPIDEMO, RT_U_FPSMP,
    RT_U_TMODEMO, RT_U_SWTDEMO, RT_U_IRQDEMO, RT_U_LOWDEMO,
    RT_U_STKDEMO, RT_U_STACKCHECK, RT_U_OVERFLOW, RT_U_FPSTAT,
    RT_U_HB, RT_U_SLEEP, RT_U_IPCDEMO, RT_U_PULSEDEMO, RT_U_ABORTDEMO,
    RT_U_LONGDEMO, RT_U_CALLTRACE,
    RT_U_FUPOKE,
    RT_U_APS, RT_U_MPART_ALLOC, RT_U_MPART_ATTACH, RT_U_MPART_FREE,
    RT_U_PARTS, RT_U_CRASHINFO, RT_U_XVM, RT_U_HEALTH,
    RT_U_LOGDEMO, RT_U_LOGLEVEL, RT_U_LOGMODS, RT_U_LOGDUMP,
    RT_U_LOGCTRL,
    RT_U_HAM_ADD, RT_U_HAM_BEAT, RT_U_HAM_LS,
    RT_U_DBGDEMO,
    RT_U_PSCIDEMO, RT_U_PSCIOFF, RT_U_PSCIRESET,
    RT_U_SMPSTAT,
};

void k_logdemo(u64 n);
void k_loglevel_args(const char *uargs);
void k_logmods(void);
void k_logdump(void);
unsigned int rt_log_mod_count(void);

long k_ham_add(const char *uname, u32 period);
long k_ham_beat(const char *uname);
void k_ham_ls(void);
void k_dbgdemo(void);
void k_pscidemo(void);
void k_pscioff(void);
void k_pscireset(void);
void rt_ham_boot(void);

void k_logctrl(const char *uargs);
u32  rt_as_pages_used(void);
u32  rt_irq_entry(u32 idx, u32 *intid, u64 *count);

struct rt_sysinfo {
    char ver[24];
    u64 tick;
    u32 el0;
    u32 rsv;
};
void rt_task_pool_init(void);
void rt_task_wake_all(u32 mask);
void rt_task_wake_sleepers(void);
rt_task_t *rt_pool_base(void);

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

typedef struct rt_sem {
    long count;
    rt_task_t *wq_head;
    rt_task_t *wq_tail;
} rt_sem_t;

#define RT_CH_MAX        16u
#define RT_CONN_MAX      24u
#define RT_MSGSLOT_MAX   8u
#define RT_NAME_MAX      32u
#define RT_MSG_BYTES     64u
#define RT_NAME_PATH     48u

struct rt_recvinfo {
    u64 rcvid;
    u32 len;
    u32 from_user;               /* Clear on copyout to EL0. */
    s64 code;
    u64 value;
};

struct rt_msg {
    u32 used;
    u32 state;                  /* queued, received, or replied */
    u32 is_pulse;
    u32 aborted;
    int sender_pid;
    u32 from_user;
    int chid;
    struct rt_msg *next;
    struct rt_open_file *fd_io, *fd_result, *fd_close;
    rt_task_t *sender;          /* NULL for a pulse or abandoned sender */
    rt_task_t *receiver;
    u32 sprio;
    s64 code;
    u64 value;
    u32 len;
    char data[RT_MSG_BYTES];
    u32 long_idx;
    rt_sem_t reply_sem;
    u32 rlen;
    char rdata[RT_MSG_BYTES];
    long status;
};

struct rt_chan {
    u32 used;
    u32 flags;
    int owner_pid;
    rt_sem_t msgs;
    struct rt_msg *queue;
    u64 generation;
};

struct rt_conn {
    u32 used;
    u32 refcnt;
    int chid;
    int owner_pid;
    u64 generation;
};

struct rt_name {
    u32 used;
    char path[RT_NAME_PATH];
    int chid;
    u64 generation;
};

int  rt_msg_ch_create(u32 flags);
int  rt_msg_ch_destroy(int chid);
int  rt_msg_conn_attach(int chid);
int  rt_msg_conn_detach(int coid);
int  rt_msg_name_attach(const char *path, int chid);
int  rt_msg_name_detach(const char *path);
int  rt_msg_name_open(const char *path);
int  rt_msg_name_prefix_open(const char *path);
long rt_msg_send(int coid, const void *sbuf, u32 slen,
                 void *rbuf, u32 rlen, u64 ticks);
long rt_msg_send_user(int coid, const void *sbuf, u32 slen,
                      void *rbuf, u32 rlen, u64 ticks, u32 *copied);
long rt_msg_recv(int chid, void *buf, u32 buflen, u64 ticks,
                struct rt_recvinfo *info);
long rt_msg_read(int chid, u64 rcvid, u64 off,
                 void *buf, u32 len);
long rt_mq_open(const char *path);
long rt_mq_send(long mqd, u64 val, u32 prio);
long rt_mq_receive_user(long mqd, void *uval, u64 ticks);
long rt_mq_close(long mqd);
long rt_mq_unlink(const char *path);
long rt_pipe_create(struct rt_proc *p);
void rt_pipe_boot(void);
void rt_blk_boot(void);
void rt_blk_srv_boot(void);
int  rt_blk_rw(u32 type, u64 sector, void *buf512, u32 ticks);
enum rt_rng_quality { RT_RNG_DEGRADED, RT_RNG_HARDWARE };
/* Only trusted providers with 32 fresh hardware bytes may claim HARDWARE. */
void rt_rng_entropy_add(const u8 seed[32], enum rt_rng_quality quality);
void rt_rng_boot(void);
void rt_rng_fill(char *buf, u32 len);
void rt_procfs_boot(void);
void rt_slog_boot(void);
u64  rt_time_mono_ns(void);
u64  rt_time_real_ns(void);
long rt_fd_create(struct rt_proc *p, const char *kpath);
long rt_fd_unlink(struct rt_proc *p, const char *kpath);
long rt_fd_dir(struct rt_proc *p, int index, char *kpath, u32 len);
int  rt_fd_seek_whence(struct rt_proc *p, int fd, u64 off, u32 whence);
long rt_msg_reply(int chid, u64 rcvid, const void *rbuf, u32 rlen,
                  long status);
long rt_msg_pulse(int coid, s64 code, u64 value);
void rt_msg_demo_server(void *arg);
void rt_msg_demo_spinner(void *arg);
void rt_msg_pulse_server(void *arg);
void rt_msg_long_server(void *arg);
void rt_msg_abort_server(void *arg);
int  rt_msg_conn_ref(int coid);
long rt_msg_send_fd(struct rt_open_file *file, struct rt_open_file *result,
                    const struct rt_fdreq *req, void *reply, u32 len, u64 ticks);
long rt_msg_close_fd(struct rt_open_file *file, u32 slot, bool wait, u64 daif);
void rt_msg_abandon_task(rt_task_t *task);
void rt_msg_timeout(rt_task_t *task);

int  rt_fd_open(struct rt_proc *p, const char *kpath);
int  rt_fd_close(struct rt_proc *p, int fd);
long rt_fd_seek(struct rt_proc *p, int fd, u32 off);
long rt_fd_read(struct rt_proc *p, int fd, char *kbuf, u32 len);
long rt_fd_write(struct rt_proc *p, int fd, const char *kbuf, u32 len);
void rt_fd_fork(struct rt_proc *pp, struct rt_proc *cp);
void rt_fd_close_all(struct rt_proc *p);
long rt_fd_poll(struct rt_proc *p, int fd);
long rt_fd_getdents64(struct rt_proc *p, int fd, char *ubuf, u32 len);
long rt_fd_fstatat(struct rt_proc *p, const char *kpath, u32 *mode, u32 *size);
long rt_fd_dup3(struct rt_proc *p, int oldfd, int newfd);
long rt_proc_child_alive(struct rt_proc *p, int pid);
u32  rt_proc_child_count(struct rt_proc *p);
int  rt_ptimer_in_pool(void *tm);
void rt_srv_boot(rt_task_t *shell);
/* FD table operations shared by the file, socket, and pipe clients. */
void fd_zero(void *dst, u32 n);
int rt_fd_reserve(struct rt_proc *p, struct rt_open_file **file);
void rt_fd_publish(struct rt_proc *p, int fd, struct rt_open_file *file);
void rt_fd_cancel(struct rt_proc *p, int fd, struct rt_open_file *file);
struct rt_open_file *rt_fd_get(struct rt_proc *p, int fd, struct rt_fd *snapshot);
struct rt_open_file *rt_fd_get_stdio(struct rt_proc *p, int fd, bool *console);
void rt_fd_put(struct rt_open_file *file);
void rt_open_file_get(struct rt_open_file *file);
void rt_open_file_put(struct rt_open_file *file);
void rt_open_file_closed(struct rt_open_file *file, long status);
void rt_fd_abandon_task(rt_task_t *task);
void rt_fd_close_exec(struct rt_proc *p);
long rt_fd_cloexec(struct rt_proc *p, int fd, long op, u64 flags);
void rt_fd_lower_limit(struct rt_proc *p, u32 limit);
int rt_fd_reserve_pair(struct rt_proc *p, int fd[2],
                       struct rt_open_file *files[2]);
void rt_fd_publish_pair(struct rt_proc *p, const int fd[2],
                        struct rt_open_file *const files[2]);
struct rt_udp_addr {
    u16 family;
    u8 port[2];
    u8 ip[4];
    u8 pad[8];
};
struct rt_udp_packet {
    struct rt_udp_addr addr;
    char data[RT_FD_DATA];
};
#define RT_SOCK_PATH 24u             /* AF_UNIX path including NUL */
int  rt_fd_socket(struct rt_proc *p, int udp);
static inline bool rt_fd_is_udp(const struct rt_open_file *file)
{
    return file->ocb >= RT_UDP_OCB;
}
long rt_fd_udp(struct rt_open_file *file, struct rt_fdreq *req,
               struct rt_udp_packet *reply);
long rt_fd_read_file(struct rt_open_file *file, char *kbuf, u32 len);
long rt_fd_write_file(struct rt_open_file *file, const char *kbuf, u32 len);
long rt_fd_bind_file(struct rt_open_file *file, const char *path);
long rt_udp_request(const struct rt_fdreq *req, struct rt_udp_packet *reply);
long rt_fd_listen(struct rt_proc *p, int fd, long backlog);
int  rt_fd_accept(struct rt_proc *p, int fd);
long rt_fd_connect(struct rt_proc *p, int fd, const char *upath);
long rt_fd_shutdown(struct rt_proc *p, int fd, long how);
void rt_sock_boot(void);

int rt_copy_from_user(void *dst, const void *src, u64 len);
int rt_copy_to_user(void *dst, const void *src, u64 len);
int rt_get_user_u32(u32 *dst, const void *src);
int rt_put_user_u32(void *dst, u32 val);
long rt_futex(struct rt_proc *p, u64 uaddr, u32 op, u32 val, u64 ticks);
long rt_futex_wake_key(struct rt_proc *p, u64 va, u32 n);
int  rt_sig_action(struct rt_proc *p, u32 sig, u64 handler, u64 restorer);
int  rt_sig_kill(int pid, u32 sig);
long rt_sig_queueinfo(long pid_or_tid, u32 sig, u64 value);
long rt_sig_queueinfo_ctx(long pid_or_tid, u32 sig, u64 value);
long rt_sig_timedwait(u32 sig, u64 ticks);
int  rt_sig_deliver(u64 *frame);
long rt_sig_return(u64 *frame);
void rt_sig_fork(struct rt_proc *pp, struct rt_proc *cp);
struct rt_proc *rt_proc_lookup(int pid);
void rt_futex_poke(struct rt_proc *p, u64 va, u64 delay);
void rt_fp_trap_cur(void);
void rt_fp_drop_task(rt_task_t *t);
void rt_fp_fork_copy(rt_task_t *dst, rt_task_t *src);

#define RT_CLONE_VM            0x100u
#define RT_CLONE_FS            0x200u
#define RT_CLONE_VFORK         0x4000u
#define RT_CLONE_FILES         0x400u
#define RT_CLONE_SIGHAND       0x800u
#define RT_CLONE_THREAD        0x10000u
#define RT_CLONE_SYSVSEM       0x40000u
#define RT_CLONE_SETTLS        0x80000u
#define RT_CLONE_PARENT_SETTID 0x100000u
#define RT_CLONE_CHILD_CLEARTID 0x200000u
#define RT_CLONE_DETACHED      0x400000u
#define RT_CLONE_NEEDS  (RT_CLONE_VM | RT_CLONE_THREAD)
#define RT_CLONE_ALLOW (RT_CLONE_NEEDS | RT_CLONE_FS | RT_CLONE_FILES | \
                        RT_CLONE_SIGHAND | RT_CLONE_SYSVSEM | RT_CLONE_SETTLS | \
                        RT_CLONE_PARENT_SETTID | RT_CLONE_CHILD_CLEARTID | \
                        RT_CLONE_DETACHED)
long sys_clone_impl(u64 *frame, u32 flags, u64 stack, u64 ptid,
                    u64 tls, u64 ctid);
void rt_thr_exit(void);
void rt_robust_exit_walk(struct rt_proc *p, rt_task_t *t);
void rt_thr_group_kill(struct rt_proc *p);
void rt_fp_trap_cur(void);
struct rt_proc *rt_proc_of(rt_task_t *t);
int  rt_proc_create(rt_task_t *leader, struct rt_proc **out);
u64  rt_proc_ttbr(struct rt_proc *p);
void rt_as_declare(struct rt_proc *p, u64 start, u64 end);
int  rt_pfault(u64 va, u64 esr);
/* tear down before publishing the zombie */
void rt_proc_exit(struct rt_proc *p, int code);
int  rt_proc_fork_as(struct rt_proc *parent,
                     struct rt_proc *child);
long sys_exec_setup_impl(u64 *frame, u64 entry, u64 sp,
                         u64 a0, u64 a1, u64 a2, u64 a3);
void rt_proc_boot_shell(rt_task_t *shell);
u64  rt_as_mmap(struct rt_proc *p, u64 hint, u64 len);
int  rt_as_munmap(struct rt_proc *p, u64 start, u64 len);
long rt_shm_create(u32 len_bytes);
long rt_shm_attach(struct rt_proc *p, long seg, u64 va);
long rt_shm_detach(struct rt_proc *p, long seg);
long rt_shm_destroy(long seg);
int  rt_shm_pfault(struct rt_proc *p, u64 va, u32 shm_id);
void rt_shm_fork(struct rt_proc *child);
void rt_shm_exit(struct rt_proc *p);
u64  rt_as_page_alloc(void);
void rt_as_page_free(u64 pa);
int  rt_as_map_user(struct rt_proc *p, u64 va, u64 pa);
int  rt_as_declare_shm(struct rt_proc *p, u64 start, u64 end, u32 shm_id);
void rt_as_shm_clear(struct rt_proc *p, u64 start, u64 end);
struct rt_proc *rt_proc_zombie_find(int pid, int *exit_code);
void rt_proc_reap(struct rt_proc *p);
rt_task_t *rt_ps_first(unsigned int *idx);
rt_task_t *rt_ps_next(unsigned int *idx);
rt_task_t *rt_idle_task(void);
int rt_task_in_pool(rt_task_t *t);
int rt_task_slot(rt_task_t *t);

void rt_cpart_init(void);
int  rt_cpart_alloc(const char *name, u32 pct);
void rt_cpart_join(u32 id, rt_task_t *t);
int  rt_cpart_tick(rt_task_t *t);
void rt_cpart_show(void);
int  rt_mpart_alloc(const char *name, u32 max_pages);
void rt_mpart_attach(struct rt_proc *p, int id);
int  rt_mpart_charge(struct rt_proc *p, u32 npages);
void rt_mpart_uncharge(struct rt_proc *p, u32 npages);
void rt_mpart_exit_all(struct rt_proc *p);
void rt_mpart_show(void);
void rt_cpart_free(int id);
void rt_mpart_free(int id);
void rt_aps_demo(void);

void rt_crash_record(struct rt_proc *p, u64 *frame,
                     u64 esr, u64 elr, u64 far, u32 code);
void rt_crash_show(void);

int rt_ramfs_core_store(const char *path, const void *buf, u32 len);

void rt_xvm_boot(void);

void rt_health_show(void);
u32  rt_crash_count(void);
u32  rt_cpart_used(void);
u32  rt_mpart_used(void);
u32  rt_proc_count(void);
int  rt_as_user_mapped(struct rt_proc *p, u64 va);
rt_task_t *rt_idle1_task(void);
void rtos_secondary_main(u32 cpu);
void rtos_secondary_entry(void);
extern char __stack_top[];
extern char __cpu1_stack_top[];

u64   rt_spin_lock(unsigned long *lk);
void  rt_spin_unlock(unsigned long *lk, u64 d);
void  rt_ipi(u32 cpu);
void  rt_resched_ipi(void);
unsigned long rt_ipi_rx(u32 cpu);
extern volatile unsigned int rt_ipi_echo;

#define RT_IRQ_TRACE_N 16
struct rt_irq_trace_ent {
    u64 tick;
    u32 iar;
    u32 switched;
    u64 cur;
    u64 next;
    u32 cur_state;
    u32 next_state;
};
extern struct rt_irq_trace_ent rt_irq_trace[RT_IRQ_TRACE_N];
extern u32 rt_irq_trace_idx;

extern u64 rt_x30_probe[3];

extern u64 rt_resume_ring[64][4];
extern u32 rt_resume_ring_idx;

void rt_sched(void);
rt_task_t *rt_pick_ready(void);
void rt_ready_push(rt_task_t *t);
void rt_ready_requeue(rt_task_t *t);
void rt_preempt_requeue(rt_task_t *t);
void rt_wake_sleeping(rt_task_t *t);
void rt_rdy_leave(rt_task_t *t, u32 state);
void rt_pi_refresh(rt_task_t *t, u32 base);
void rt_mutex_timeout(rt_task_t *t);
bool rt_rdy_orphan(rt_task_t *t);
int  rt_higher_ready_than(rt_task_t *cur);
int  rt_rdy_audit(int *c, int *p, unsigned long *v1, unsigned long *v2);
void rt_wake_rx(void);
void rt_tick_bookkeep(void);
int  rt_need_switch(void);

void rt_puts(const char *s);
void rt_puts_n(const char *s, u32 len);
void rt_puts_u64(const char *pfx, u64 v, const char *sfx);
void rt_puts_hex(const char *pfx, u64 v, const char *sfx);
void rt_uart_drain_isr(void);
int  rt_getc_nb(void);
int  rt_rx_pending(void);

void rt_shell_task(void *arg);

void rt_fp_task(void *arg);
void rt_fp_dual_task(void *arg);
void rt_fp_smp_a_task(void *arg);
void rt_fp_smp_b_task(void *arg);
void rt_fp_dual_a_task(void *arg);
void rt_sync_fault(void);
extern rt_task_t *rt_fp_owner_arr[RT_NCPU];
extern u32 rt_fp_stat_arr[RT_NCPU];
extern u32 rt_fp_saves;
#define rt_fp_owner (rt_fp_owner_arr[rt_cpu_id()])
#define rt_fp_stat  (rt_fp_stat_arr[rt_cpu_id()])
u32 rt_fp_stat_total(void);

rt_task_t *rt_irq_dispatch(void);
void rt_idle_loop(void) __attribute__((noreturn));

/* Pass the pre-switch DAIF in x1. */
void rt_switch_to(rt_task_t *next, u64 daif);
void rt_frame_init(rt_task_t *t, void *stack_top, void (*entry)(void *), void *arg);
void rt_bookkeep_violation(rt_task_t *old, u64 poison_sp, u64 ksp, u64 site,
                           u64 elr, u64 spsr, u64 next, u64 sp_el1,
                           u64 sp_el0, u64 spsel);

u64 rt_daif_save(void);
void rt_daif_load(u64 d);

typedef struct rt_mutex {
    unsigned long lock;          /* protects owner, nest and waiters */
    rt_task_t *owner;
    u32 nest;
    rt_task_t *wq_head;
    rt_task_t *wq_tail;
} rt_mutex_t;

void rt_sem_init(rt_sem_t *s, long init);
long rt_sem_take(rt_sem_t *s);
long rt_sem_give(rt_sem_t *s);
void rt_mutex_init(rt_mutex_t *m);
long rt_mutex_take(rt_mutex_t *m);
long rt_mutex_give(rt_mutex_t *m);

#define RT_WAIT_FOREVER (~0UL)
#define RT_TIMEOUT      (-2L)
long rt_sem_take_to(rt_sem_t *s, u64 ticks);
long rt_mutex_take_to(rt_mutex_t *m, u64 ticks);
void rt_timeout_unpend(rt_task_t *t);
void rt_pend_disarm(rt_task_t *t);

void rt_panic(const char *why, unsigned int slot) __attribute__((noreturn));
void rt_panic_fault(const char *why) __attribute__((noreturn));
void rt_calltrace(void);

void *rt_cur_stack_limit(void);
void *rt_cur_stack_floor(void);
u32   rt_cur_stack_margin(unsigned int slot);
int   rt_stack_slot_ok(unsigned int slot);

void rt_wq_push(rt_task_t **head, rt_task_t **tail, rt_task_t *t);
void rt_handoff(rt_task_t **head, rt_task_t **tail);

#define RT_QCAP 8u

typedef struct rt_event_waiter {
    rt_task_t *t;
    u32 want;
    int and_mode;
} rt_event_waiter_t;

typedef struct rt_event {
    u32 flags;
    unsigned int nw;
    rt_event_waiter_t wait[RT_POOL_MAX];
} rt_event_t;

typedef struct rt_queue {
    u64 buf[RT_QCAP];
    u32 head, count, cap;
    rt_task_t *rx_h, *rx_t;
    rt_task_t *tx_h, *tx_t;
} rt_queue_t;

void rt_event_init(rt_event_t *e);
int rt_event_wait(rt_event_t *e, u32 want, int and_mode, u32 *got);
void rt_event_set(rt_event_t *e, u32 bits);
void rt_queue_init(rt_queue_t *q, u32 cap);
int rt_queue_send(rt_queue_t *q, u64 msg);
int rt_queue_recv(rt_queue_t *q, u64 *msg);
int rt_queue_send_to(rt_queue_t *q, u64 msg, u64 ticks);
int rt_queue_recv_to(rt_queue_t *q, u64 *msg, u64 ticks);

void rt_demo_sem(void);
void rt_demo_mutex(void);
void rt_demo_pi(void);
void rt_demo_fpdual(void);
void rt_demo_event(void);
void rt_demo_smp(void);
void rt_demo_smpstat(void);
void rt_demo_ipi(void);
void rt_demo_fpsmp(void);
void rt_demo_queue(void);
void rt_demo_tmo(void);
void rt_demo_stk(void);
void rt_demo_overflow(void);

#define RT_TMAX 8u

typedef struct rt_timer {
    u64 deadline;
    u64 period;
    void (*fn)(void *);
    void *arg;
} rt_timer_t;

void rt_timer_init(rt_timer_t *t, void (*fn)(void *), void *arg);
int  rt_timer_start(rt_timer_t *t, u64 ticks, int periodic);
void rt_timer_stop(rt_timer_t *t);
void rt_timer_tick(void);

struct rt_ptimer {
    rt_timer_t tm;
    struct rt_proc *owner;
    int slot;
    int armed;
    u64 interval_ns;
    int signo;
    u64 value;
    u64 target_tid;
    u32 is_itimer;
    u32 overrun;
    u32 firing;
};

void rt_demo_swt(void);

#define RT_IRQ_MAX 8
void (*rt_irq_register(u32 intid, void (*isr)(void), u32 wake_mask))(void);
void (*rt_irq_swap_uart(void (*isr)(void)))(void);

/* Reserve room for the exception frame and the timer interrupt call chain. */
#define RT_ISR_BUDGET  384u
#define RT_GUARD_LINE  640u

void rt_demo_irq(void);
void rt_demo_low(void);

#endif /* RTOS_H */
