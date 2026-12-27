/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef RTOS_H
#define RTOS_H

#include <stdbool.h>
#include "include/rt_board.h"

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

#define RT_ADMIN_BIT 0x0002u
#define RT_RX_BIT    0x0001u
#define RT_SIG_BIT    0x0008u
#define RT_PROC_BIT  0x0004u

#include "include/rt_sched.h"

#include "include/rt_errno.h"

#define ES_NR_read        63
#define ES_NR_write       64
#define ES_NR_getpid      172
#define ES_NR_sysinfo     512
#define ES_NR_hvc         513
#define ES_NR_demo        514
#define ES_NR_MAX         600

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
#define RT_XSPACE_BASE     (RT_RAM_BASE + 0x01000000UL)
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
#define RT_FDOP_MMAP_PAGE 21u
#define RT_FDOP_FSTAT    22u
#define RT_FDOP_TRUNCATE 23u
#define RT_FDOP_MKDIR    24u
#define RT_FDOP_RENAME   25u
#define RT_FDCREATE_STRICT_PARENT 1u
#define RT_FDWRITE_APPEND         1u
#define RT_FDUNLINK_DIR           1u
#define RT_UDP_OCB      0x10000u
#define RT_UDP_SEND_LOCAL (1u << 16)

enum { RT_WSRC_NONE = 0, RT_WSRC_RX, RT_WSRC_SEM, RT_WSRC_MUT,
       RT_WSRC_FUTX, RT_WSRC_FPI, RT_WSRC_MSG, RT_WSRC_SLEEP,
       RT_WSRC_HRTIMER };

/* Byte capacities: inline request payload and separate IPC reply. */
#define RT_FD_DATA      44u
#define RT_FD_RDATA     64u
struct rt_fdreq {
    u32 op;
    union {
        struct {
            u32 a, ocb, rsv;
            char data[RT_FD_DATA];
        };
        struct {
            u32 count, handle, flags;
            char bytes[RT_FD_DATA];
        } io;
        struct {
            u32 flags, handle, mode;
            char name[RT_FD_DATA];
        } path;
    };
};
_Static_assert(sizeof(struct rt_fdreq) == 60, "fd request size");
_Static_assert(__builtin_offsetof(struct rt_fdreq, io.bytes) == 16, "fd data");
_Static_assert(__builtin_offsetof(struct rt_fdreq, path.name) == 16, "fd path");

struct rt_fdrename {
    struct rt_fdreq req;
    char dst[RT_FD_DATA];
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
#define RT_SIG_IGN          1UL
#define RT_SIG_KILL         9u
#define RT_SIG_STOP         19u
#define RT_SIG_FIXED        ((1u << RT_SIG_KILL) | (1u << RT_SIG_STOP))

/* Signal action flags (Linux arm64 values). Only these bits are honored. */
#define ES_SA_SIGINFO       4u
#define ES_SA_RESTORER      0x04000000u
#define ES_SA_RESTART       0x10000000u
#define ES_SA_SUPPORTED     (ES_SA_SIGINFO | ES_SA_RESTORER | ES_SA_RESTART)

/*
 * Real-time signal class: 24..31 queue FIFO without coalescing in a static
 * per-process ring; 1..23 keep the classic coalescing bitmap face.
 */
#define ES_SIGRT_MIN        24u
#define RT_SIGQ_DEPTH       8u
#define ES_SI_USER          0
#define ES_SI_QUEUE         (-1)

/*
 * SA_SIGINFO user-stack frame: siginfo_t (128B) followed by ucontext_t
 * (4560B) in the Linux arm64 layout. Offsets are from the ucontext base.
 */
#define RT_SIGINFO_BYTES    128u
#define RT_UC_BYTES         4560u
#define RT_SIGFRAME_BYTES   (RT_SIGINFO_BYTES + RT_UC_BYTES)
#define RT_SI_SIGNO_OFF     0u
#define RT_SI_CODE_OFF      8u
#define RT_SI_PID_OFF       16u
#define RT_SI_VALUE_OFF     24u
#define RT_UC_STACK_OFF     16u
#define RT_UC_MCONTEXT_OFF  48u
#define RT_MC_FAULT_OFF     48u
#define RT_MC_REGS_OFF      56u
#define RT_MC_SP_OFF        304u
#define RT_MC_PC_OFF        312u
#define RT_MC_PSTATE_OFF    320u
#define RT_MC_RESERVED_OFF  336u
#define RT_UC_SIGMASK_OFF   4432u
#define RT_ARM64_CTX_MAGIC  0x46508001u
/* Restored PSTATE keeps NZCV only: EL0t, no debug/DAIF/privilege bits. */
#define RT_PSTATE_USER_MASK 0xF0000000ULL
#define RT_FUTEX_WAIT       0u
#define RT_FUTEX_WAKE       1u
#define RT_FUTEX_REQUEUE    3u
#define RT_FUTEX_LOCK_PI    6u
#define RT_FUTEX_UNLOCK_PI  7u
#define RT_FUTEX_WAIT_BITSET  9u
#define RT_FUTEX_PRIVATE_FLAG 128u
#define RT_FUTEX_TID_MASK   0x3FFFFFFFu
#define RT_FUTEX_OWNER_DIED 0x40000000u
#define RT_FUTEX_WAITERS    0x80000000u

#define ES_MAP_SHARED       0x01u
#define ES_MAP_PRIVATE      0x02u
#define ES_MAP_FIXED        0x10u
#define ES_MAP_ANONYMOUS    0x20u
#define ES_MAP_ALLOWED      (ES_MAP_SHARED | ES_MAP_PRIVATE | \
                             ES_MAP_FIXED | ES_MAP_ANONYMOUS)

#define ES_NR_ioctl         29
#define ES_NR_lseek         62
#include "include/rt_errno.h"

#define ES_NR_readv         65
#define ES_NR_writev        66
#define ES_NR_exit_group    94
#define ES_NR_set_tid_address 96
#define ES_NR_rt_sigprocmask 135
#define ES_NR_rt_sigtimedwait 137
#define ES_NR_rt_sigqueueinfo 138
#define ES_NR_gettid         178
#define ES_NR_clone          220
#define ES_NR_execve         221

#define ES_NR_getcwd         17
#define ES_NR_dup            23
#define ES_NR_dup3           24
#define ES_NR_fcntl          25
#define ES_NR_mkdirat        34
#define ES_NR_unlinkat       35
#define ES_NR_renameat       38
#define ES_NR_ftruncate      46
#define ES_NR_faccessat      48
#define ES_NR_chdir          49
#define ES_NR_fchdir         50
#define ES_NR_fchmodat       53
#define ES_NR_openat         56
#define ES_NR_close          57
#define ES_NR_pipe2          59
#define ES_NR_getdents64     61
#define ES_NR_newfstatat     79
#define ES_NR_fstat          80
#define ES_NR_sync           81
#define ES_NR_utimensat      88
#define ES_NR_umask          166
#define ES_NR_renameat2      276
#define ES_NR_faccessat2     439
#define ES_NR_setuid         105
#define ES_NR_setgid         106
#define ES_NR_clock_settime  112
#define ES_NR_clock_gettime  113
#define ES_NR_clock_getres   114
#define ES_NR_clock_nanosleep 115
#define ES_NR_nanosleep      101
#define ES_CLOCK_REALTIME    0u
#define ES_CLOCK_MONOTONIC   1u
#define ES_TIMER_ABSTIME     1u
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
#define ES_NR_console_fork 584
#define ES_NR_admin_request 585
/* Private wait-any metadata for init's console child. Low 16 bits keep
 * the normal wait status, including an explicit exit(126) or exit(127). */
#define RT_CONSOLE_NOEXEC     (1u << 16)
#define RT_CONSOLE_ABNORMAL   (1u << 17)
#define RT_CONSOLE_INTERACTED (1u << 18)
#define ES_NR_socket      198
#define ES_NR_bind        200
#define ES_NR_listen      201
#define ES_NR_accept      202
#define ES_NR_connect     203
#define ES_NR_sendto      206
#define ES_NR_recvfrom    207
#define ES_NR_shutdown    210
#define CAP_VFS    0x1ULL
#define CAP_SPAWN  0x2ULL
#define CAP_KILL   0x4ULL
#define CAP_MM     0x8ULL
/* Keep the original low bits stable. Only named bits can be granted. */
#define CAP_TIME_SET  (1ULL << 4)
#define CAP_NET_RAW   (1ULL << 5)
#define CAP_NET_UDP   (1ULL << 32)
#define CAP_XVM_ADMIN (1ULL << 40)
#define CAP_HAM_ADMIN (1ULL << 48)
#define CAP_USER (CAP_VFS | CAP_SPAWN | CAP_KILL | CAP_MM | CAP_NET_UDP)
#define CAP_ALL  (CAP_USER | CAP_TIME_SET | CAP_NET_RAW | CAP_XVM_ADMIN | CAP_HAM_ADMIN)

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

/* Linux arm64 openat/at/fcntl flags. Note arm64 O_DIRECTORY is 040000. */
#define ES_O_ACCMODE      0x3u
#define ES_O_CREAT        0x40u
#define ES_O_EXCL         0x80u
#define ES_O_TRUNC        0x200u
#define ES_O_APPEND       0x400u
#define ES_O_DIRECTORY    0x4000u
#define ES_O_CLOEXEC      0x80000u

#define ES_AT_FDCWD       (-100)
#define ES_AT_SYMLINK_NOFOLLOW 0x100u
#define ES_AT_EACCESS     0x200u
#define ES_AT_REMOVEDIR   0x200u
#define ES_AT_EMPTY_PATH  0x1000u

#define ES_F_DUPFD        0
#define ES_F_GETFD        1
#define ES_F_SETFD        2
#define ES_F_GETFL        3
#define ES_F_SETFL        4
#define ES_F_DUPFD_CLOEXEC 1030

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
    RT_U_HAM_ARM, RT_U_HAM_POLL, RT_U_HAM_EXIT,
    RT_U_TASK_PRIO,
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
enum ham_condition { HAM_MISSED, HAM_TIMEOUT, HAM_ERROR, HAM_EXIT, HAM_COUNT };
enum ham_action { HAM_NONE, HAM_LOG, HAM_RESTART, HAM_TRIP };
struct ham_policy {
    char name[12];
    u32 heartbeat, timeout, limit;
    u8 action[HAM_COUNT];
};
long k_ham_arm(const struct ham_policy *policy, u32 retries, int pid);
long k_ham_event(int exited, long status);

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

#include "include/rt_mm.h"

#include "include/rt_ipc.h"
_Static_assert(RT_FD_RDATA <= RT_MSG_BYTES, "fd reply fits IPC");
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

#include "include/rt_fs.h"

#include "include/rt_sig.h"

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
bool rt_thr_single_leader(struct rt_proc *p);
u32 rt_group_pin(struct rt_proc *p);
void rt_group_release(u32 mask);
void rt_migrate_current(void);
void rt_fp_release_cpu(rt_task_t *t);
bool rt_stop_member(rt_task_t *t);
bool rt_ptimer_idle(struct rt_proc *p);
bool rt_sleep_drain(rt_task_t *t);
bool rt_thr_begin_exit(struct rt_proc *p, bool group, int *code, u32 *members);
void rt_fp_trap_cur(void);
struct rt_proc *rt_proc_of(rt_task_t *t);
void rt_proc_publish(struct rt_proc *p);
int  rt_proc_create(struct rt_proc *parent, rt_task_t *leader, struct rt_proc **out);
void rt_proc_lower_child_limit(struct rt_proc *p, u32 limit);
u64  rt_proc_ttbr(struct rt_proc *p);
void rt_as_declare(struct rt_proc *p, u64 start, u64 end);
int  rt_pfault(u64 va, u64 esr);
/* tear down before publishing the zombie */
void rt_proc_exit(struct rt_proc *p, int code);
int  rt_proc_fork_as(struct rt_proc *parent,
                     struct rt_proc *child);
bool rt_as_exec_valid(struct rt_proc *p, u64 entry, u64 sp);
long sys_exec_setup_impl(u64 *frame, u64 entry, u64 sp,
                         u64 a0, u64 a1, u64 a2, u64 a3);
void rt_proc_boot_shell(rt_task_t *shell);
u64  rt_as_mmap(struct rt_proc *p, u64 hint, u64 len);
long rt_as_mmap_flags(struct rt_proc *p, u64 hint, u64 len,
                      u32 prot, u32 flags);
long rt_as_mmap_file_pages(struct rt_proc *p, u64 hint, u64 len,
                           u32 prot, u32 flags, const u64 *pages, u32 npages);
int  rt_as_munmap(struct rt_proc *p, u64 start, u64 len);
int  rt_as_pool_owned_pa(u64 pa);
long rt_shm_create(u32 len_bytes);
long rt_shm_attach(struct rt_proc *p, long seg, u64 va);
long rt_shm_detach(struct rt_proc *p, long seg);
long rt_shm_destroy(long seg);
int  rt_shm_pfault(struct rt_proc *p, u64 va, u32 shm_id);
void rt_shm_put(u32 id);
u64  rt_as_page_alloc(void);
void rt_as_page_free(u64 pa);
int  rt_as_map_user(struct rt_proc *p, u64 va, u64 pa);
long rt_as_attach_shm(struct rt_proc *p, u32 id, const u64 *pages, u32 count);
int  rt_as_detach_shm(struct rt_proc *p, u32 id);
struct rt_proc *rt_proc_zombie_find(struct rt_proc *parent, int pid);
void rt_proc_reap(struct rt_proc *p);
static inline bool rt_task_is_live(const rt_task_t *t)
{
    return t->state != RT_FREE && t->state != RT_DEAD &&
           t->state != RT_CREATING;
}

rt_task_t *rt_task_find_by_id(u64 tid);
rt_task_t *rt_ps_first(unsigned int *idx);
rt_task_t *rt_ps_next(unsigned int *idx);
rt_task_t *rt_idle_task(unsigned int cpu);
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

#define RT_CORE_BYTES (512u + RT_POOL_MAX * 412u)
void rt_crash_snapshot(rt_task_t *t, const u64 *frame);
u32 rt_core_take(u32 pid, u8 *dst);
void rt_panic_eoi(void);
int rt_kdump_save(void);
u32 rt_log_tail(char *out);
void rt_kdump_show(bool logs);

void rt_xvm_boot(void);

void rt_health_show(void);
u32  rt_crash_count(void);
u32  rt_cpart_used(void);
u32  rt_mpart_used(void);
u32  rt_proc_count(void);
int  rt_as_user_mapped(struct rt_proc *p, u64 va);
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

#ifdef RT_TRACE_RETURN
extern u64 rt_resume_ring[64][4];
extern u32 rt_resume_ring_idx;
#endif

void rt_sched(void);
rt_task_t *rt_pick_ready(void);
void rt_ready_push(rt_task_t *t);
void rt_ready_requeue(rt_task_t *t);
void rt_preempt_requeue(rt_task_t *t);
void rt_wake_sleeping(rt_task_t *t);
void rt_rdy_leave(rt_task_t *t, u32 state);
void rt_pi_refresh(rt_task_t *t, u32 base);
void rt_mutex_timeout(rt_task_t *t);
void rt_futex_timeout(rt_task_t *t);
bool rt_timeout_unpend_checked(rt_task_t *t);
void rt_futex_pi_owner_exit(struct rt_proc *p, rt_task_t *dying,
                            bool in_addr_space);
void rt_futex_pi_robust_handle(struct rt_proc *p, rt_task_t *dying, u64 va);
bool rt_rdy_orphan(rt_task_t *t);
int  rt_higher_ready_than(rt_task_t *cur);
int  rt_rdy_audit(int *c, int *p, unsigned long *v1, unsigned long *v2);
void rt_tick_bookkeep(void);
int  rt_need_switch(void);
void rt_request_resched(void);
void rt_clear_need_switch(void);

void rt_puts(const char *s);
void rt_puts_n(const char *s, u32 len);
void rt_puts_u64(const char *pfx, u64 v, const char *sfx);
void rt_puts_hex(const char *pfx, u64 v, const char *sfx);
void rt_uart_drain_isr(void);
bool rt_admin_pending(void);
bool rt_admin_rescue(void);
void rt_admin_wake(void);
bool rt_console_sleeping(void);
bool rt_console_foreground(struct rt_proc *p);
bool rt_console_bind(struct rt_proc *p);
void rt_console_revoke(struct rt_proc *p);
bool rt_take_ctrl_c(void);
int  rt_getc_nb(void);
int  rt_rx_pending(void);

void rt_init_task(void *arg);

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
void rt_wait_locked(unsigned long *lock, rt_task_t **head, rt_task_t **tail,
                    u32 source, u64 deadline);
bool rt_wake_one_locked(rt_task_t **head, rt_task_t **tail);
void rt_wait_timeout(rt_task_t *t);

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
    unsigned long lock;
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

#include "include/rt_timer.h"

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
