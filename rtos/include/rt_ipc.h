/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef RT_IPC_H
#define RT_IPC_H

/* Fragment of rtos.h, included in place; not self-contained. */

typedef struct rt_sem {
    unsigned long lock;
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
    u64 receipt;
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
    int handle;
    struct rt_proc *owner;
    bool public_ipc;
    rt_sem_t msgs;
    struct rt_msg *queue;
    u64 generation;
};

struct rt_conn {
    u32 used;
    u32 refcnt;
    int chid;
    int handle;
    struct rt_proc *holders[RT_PROC_MAX];
    u64 generation;
};

struct rt_name {
    u32 used;
    char path[RT_NAME_PATH];
    int chid;
    u64 generation;
};

int  rt_msg_user_create(u32 flags);
int  rt_msg_user_open(const char *path);
int  rt_msg_user_detach(int handle);
int  rt_msg_user_unlink(const char *path);
void rt_msg_fork(struct rt_proc *parent, struct rt_proc *child);
void rt_msg_exit(struct rt_proc *p);
int  rt_msg_ch_create(u32 flags);
int  rt_msg_ch_destroy(int chid);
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
#define RT_MQ_NAME 16
void rt_mq_fork(struct rt_proc *parent, struct rt_proc *child);
void rt_mq_exit(struct rt_proc *p);
void rt_mq_abandon(rt_task_t *task);
long rt_mq_open(const char *path);
long rt_mq_send(long mqd, u64 val, u32 prio);
long rt_mq_receive_user(long mqd, void *uval, u64 ticks);
long rt_mq_close(long mqd);
long rt_mq_unlink(const char *path);

#endif /* RT_IPC_H */
