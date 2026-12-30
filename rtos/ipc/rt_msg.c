/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"

static struct rt_chan chans[RT_CH_MAX];
static unsigned long msg_lock;
static struct rt_conn conns[RT_CONN_MAX];
static struct rt_msg msgs[RT_MSGSLOT_MAX];
/*
 * Final CLOSE has admission capacity even when all ordinary slots are busy.
 */
static struct rt_msg fd_closes[RT_OPEN_FILE_MAX];

enum { MSG_QUEUED, MSG_RECEIVED, MSG_REPLIED, MSG_ORPHANED };

static bool channel_has_fd_requests(int chid);
static bool msg_post(rt_sem_t *sem);
static struct rt_name names[RT_NAME_MAX];

/* Out-of-line payloads stay allocated until the message slot is released. */
static u8   long_used[RT_MSGLONG_MAX];
static char long_bufs[RT_MSGLONG_MAX][RT_MSG_LONG];

static u32 long_alloc(void)
{
    u32 i;

    for (i = 0; i < RT_MSGLONG_MAX; i++)
        if (!long_used[i]) {
            long_used[i] = 1;
            return i + 1;
        }
    return 0;
}

static void long_free(u32 idx1)
{
    if (idx1 && idx1 <= RT_MSGLONG_MAX)
        long_used[idx1 - 1] = 0;
}

static void msg_copy(void *dst, const void *src, u32 n)
{
    const char *s = src;
    char *d = dst;

    while (n--)
        *d++ = *s++;
}

static void msg_zero(void *dst, u32 n)
{
    char *d = dst;

    while (n--)
        *d++ = 0;
}

/* EL0 handles never alias internal slot numbers or wrap into a stale grant.
 * All grants, including inheritance and revocation, are serialized by msg_lock. */
static int last_handle = RT_CH_MAX + RT_CONN_MAX;
static u64 last_receipt;

static int channel_slot(int handle)
{
    for (u32 i = 0; i < RT_CH_MAX; i++) {
        struct rt_chan *ch = &chans[i];

        if (ch->used && ch->handle == handle &&
            (!ch->owner || ch->owner == rt_cur->proc))
            return (int)i + 1;
    }
    return 0;
}

static int channel_create(u32 flags, struct rt_proc *owner, bool public_ipc)
{
    u64 d = rt_spin_lock(&msg_lock);
    u32 i;

    /* Claim and initialize one slot before another creator can select it. */
    for (i = 0; i < RT_CH_MAX; i++) {
        if (!chans[i].used && (!owner || last_handle < 0x7fffffff)) {
            u64 generation = chans[i].generation + 1;

            msg_zero(&chans[i], sizeof(chans[i]));
            chans[i].generation = generation;
            chans[i].flags = flags;
            chans[i].owner = owner;
            chans[i].public_ipc = public_ipc;
            int handle = owner ? ++last_handle : (int)i + 1;
            chans[i].handle = handle;
            rt_sem_init(&chans[i].msgs, 0);
            chans[i].used = 1;
            rt_spin_unlock(&msg_lock, d);
            return handle;
        }
    }
    rt_spin_unlock(&msg_lock, d);
    return -12;
}

int rt_msg_ch_create(u32 flags)
{
    return channel_create(flags, NULL, false);
}

int rt_msg_user_create(u32 flags)
{
    return rt_cur->proc ? channel_create(flags, rt_cur->proc, true) : -ES_EPERM;
}

int rt_msg_ch_destroy(int chid)
{
    struct rt_chan *ch;
    u64 d;

    d = rt_spin_lock(&msg_lock);
    chid = channel_slot(chid);
    if (!chid) {
        rt_spin_unlock(&msg_lock, d);
        return -22;
    }
    ch = &chans[chid - 1];
    /*
     * Preserve ordinary channel destruction and client deadlines. FD requests
     * must finish before this channel can be recycled.
     */
    if (channel_has_fd_requests(chid)) {
        rt_spin_unlock(&msg_lock, d);
        return -16;
    }
    for (u32 i = 0; i < RT_MSGSLOT_MAX; i++) {
        struct rt_msg *m = &msgs[i];

        if (!m->used || m->chid != chid || m->state == MSG_REPLIED)
            continue;
        if (m->sender) {
            m->receiver = NULL;
            if (ch->owner) {
                /* A user server can exit while a client waits indefinitely. */
                m->state = MSG_REPLIED;
                m->status = -ES_ESRCH;
                msg_post(&m->reply_sem);
            } else {
                m->state = MSG_ORPHANED;
            }
        } else {
            long_free(m->long_idx);
            m->used = 0;
        }
    }
    for (u32 i = 0; i < RT_NAME_MAX; i++)
        if (names[i].used && names[i].chid == chid)
            names[i].used = 0;
    ch->queue = NULL;
    ch->used = 0;
    while (ch->msgs.wq_head)
        msg_post(&ch->msgs);
    rt_spin_unlock(&msg_lock, d);
    return 0;
}

static struct rt_conn *connection(int coid)
{
    if (coid <= 0 || (u32)coid > RT_CONN_MAX || !conns[coid - 1].used)
        return NULL;
    return &conns[coid - 1];
}

static struct rt_chan *connection_channel(int coid)
{
    struct rt_conn *conn = connection(coid);
    struct rt_chan *ch;

    if (!conn)
        return NULL;
    ch = &chans[conn->chid - 1];
    return ch->used && ch->generation == conn->generation ? ch : NULL;
}

static int holder_index(struct rt_conn *conn, struct rt_proc *p)
{
    for (u32 i = 0; i < RT_PROC_MAX; i++)
        if (conn->holders[i] == p)
            return (int)i;
    return -1;
}

static int user_connection(int handle)
{
    if (rt_cur->proc && handle > 0)
        for (u32 i = 0; i < RT_CONN_MAX; i++)
            if (conns[i].used && conns[i].handle == handle &&
                holder_index(&conns[i], rt_cur->proc) >= 0)
                return (int)i + 1;
    return 0;
}

static void drop_holder(struct rt_conn *conn, struct rt_proc *p)
{
    int index = holder_index(conn, p);

    if (index >= 0) {
        conn->holders[index] = NULL;
        if (--conn->refcnt == 0)
            conn->used = 0;
    }
}

int rt_msg_user_detach(int handle)
{
    u64 d = rt_spin_lock(&msg_lock);
    int slot = user_connection(handle);

    if (slot)
        drop_holder(&conns[slot - 1], rt_cur->proc);
    rt_spin_unlock(&msg_lock, d);
    return slot ? 0 : -ES_EINVAL;
}

void rt_msg_fork(struct rt_proc *parent, struct rt_proc *child)
{
    u64 d = rt_spin_lock(&msg_lock);

    for (u32 i = 0; i < RT_CONN_MAX; i++) {
        struct rt_conn *c = &conns[i];

        if (c->used && c->handle && holder_index(c, parent) >= 0) {
            /* The unpublished child occupies one of RT_PROC_MAX slots. */
            int free_slot = holder_index(c, NULL);

            if (free_slot < 0)
                rt_panic_fault("IPC holder table inconsistent");
            c->holders[free_slot] = child;
            c->refcnt++;
        }
    }
    rt_spin_unlock(&msg_lock, d);
}

void rt_msg_exit(struct rt_proc *p)
{
    u64 d = rt_spin_lock(&msg_lock);

    for (u32 i = 0; i < RT_CONN_MAX; i++)
        if (conns[i].used && conns[i].handle)
            drop_holder(&conns[i], p);
    for (u32 i = 0; i < RT_CH_MAX; i++) {
        if (chans[i].used && chans[i].owner == p) {
            int handle = chans[i].handle;

            rt_spin_unlock(&msg_lock, d);
            rt_msg_ch_destroy(handle);
            d = rt_spin_lock(&msg_lock);
        }
    }
    rt_spin_unlock(&msg_lock, d);
}

static int conn_attach_locked(int chid, bool user)
{
    struct rt_chan *ch;
    u32 i;

    if (chid <= 0 || (u32)chid > RT_CH_MAX || !chans[chid - 1].used)
        return -22;
    ch = &chans[chid - 1];
    for (i = 0; i < RT_CONN_MAX; i++) {
        if (!conns[i].used && (!user || last_handle < 0x7fffffff)) {
            conns[i] = (struct rt_conn){
                .used = 1, .refcnt = 1, .chid = chid,
                .handle = user ? ++last_handle : 0,
                .holders = { user ? rt_cur->proc : NULL },
                .generation = ch->generation,
            };
            return user ? conns[i].handle : (int)i + 1;
        }
    }
    if (user)
        return -12;
    for (i = 0; i < RT_CONN_MAX; i++) {
        if (conns[i].used && !conns[i].handle && conns[i].chid == chid &&
            conns[i].generation == ch->generation) {
            conns[i].refcnt++;
            return (int)i + 1;
        }
    }
    return -12;
}

int rt_msg_conn_detach(int coid)
{
    u64 d = rt_spin_lock(&msg_lock);
    struct rt_conn *conn = connection(coid);

    if (conn && --conn->refcnt == 0)
        conn->used = 0;
    rt_spin_unlock(&msg_lock, d);
    return conn ? 0 : -22;
}

int rt_msg_conn_ref(int coid)
{
    u64 d = rt_spin_lock(&msg_lock);
    struct rt_conn *conn = connection(coid);

    if (conn)
        conn->refcnt++;
    rt_spin_unlock(&msg_lock, d);
    return conn ? 0 : -22;
}

static int name_cmp(const char *a, const char *b)
{
    while (*a == *b) {
        if (*a == '\0')
            return 0;
        a++; b++;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

static int name_len_ok(const char *p)
{
    u32 n = 0;

    while (n < RT_NAME_PATH && p[n])
        n++;
    return n < RT_NAME_PATH && n > 0 && p[0] == '/';
}

int rt_msg_name_attach(const char *path, int chid)
{
    u64 d = rt_spin_lock(&msg_lock);
    int ret = -22;
    u32 i, j;

    chid = channel_slot(chid);
    if (!chid || !name_len_ok(path))
        goto out;
    ret = -17;
    for (i = 0; i < RT_NAME_MAX; i++)
        if (names[i].used && name_cmp(names[i].path, path) == 0)
            goto out;
    ret = -12;
    for (i = 0; i < RT_NAME_MAX; i++) {
        if (!names[i].used) {
            for (j = 0; j + 1 < RT_NAME_PATH && path[j]; j++)
                names[i].path[j] = path[j];
            names[i].path[j] = '\0';
            names[i].chid = chid;
            names[i].generation = chans[chid - 1].generation;
            names[i].used = 1;
            ret = 0;
            break;
        }
    }
out:
    rt_spin_unlock(&msg_lock, d);
    return ret;
}

static int name_detach(const char *path, struct rt_proc *owner)
{
    u64 d = rt_spin_lock(&msg_lock);
    int ret = -2;
    u32 i;

    for (i = 0; i < RT_NAME_MAX; i++)
        if (names[i].used && name_cmp(names[i].path, path) == 0) {
            if (chans[names[i].chid - 1].owner != owner) {
                ret = -ES_EPERM;
                break;
            }
            names[i].used = 0;
            ret = 0;
            break;
        }
    rt_spin_unlock(&msg_lock, d);
    return ret;
}

int rt_msg_name_detach(const char *path)
{
    return name_detach(path, NULL);
}

int rt_msg_user_unlink(const char *path)
{
    return rt_cur->proc ? name_detach(path, rt_cur->proc) : -ES_EPERM;
}

static int name_open(const char *path, bool user)
{
    u64 d;
    int coid = -2;
    u32 i;

    if (!name_len_ok(path))
        return -22;
    d = rt_spin_lock(&msg_lock);
    for (i = 0; i < RT_NAME_MAX; i++)
        if (names[i].used && name_cmp(names[i].path, path) == 0) {
            int chid = names[i].chid;

            struct rt_chan *ch = &chans[chid - 1];

            if (ch->generation == names[i].generation && ch->public_ipc == user)
                coid = conn_attach_locked(chid, user);
            break;
        }
    rt_spin_unlock(&msg_lock, d);
    return coid;
}

int rt_msg_name_open(const char *path)
{
    return name_open(path, false);
}

int rt_msg_user_open(const char *path)
{
    return rt_cur->proc ? name_open(path, true) : -ES_EPERM;
}

/* Route by longest prefix and let the server resolve the full path. */
int rt_msg_name_prefix_open(const char *path)
{
    char pre[RT_NAME_PATH];
    u32 n = 0;

    if (!path)
        return -22;
    while (path[n] && n < sizeof(pre) - 1) {
        pre[n] = path[n];
        n++;
    }
    pre[n] = '\0';
    if (path[n])
        return -36;
    for (;;) {
        int coid = rt_msg_name_open(pre);

        if (coid >= 0)
            return coid;
        while (n > 1 && pre[n - 1] != '/')
            n--;
        if (n <= 1)
            return -2;
        n--;
        pre[n] = '\0';
    }
}

/*
 * The IPC lock serializes queue ownership, reply and timeout. Waiters arm
 * under that lock and drop it before calling the scheduler.
 */
static bool msg_post(rt_sem_t *sem)
{
    rt_task_t *task = sem->wq_head;

    sem->count++;
    if (!task)
        return false;
    rt_timeout_unpend(task);
    rt_pend_disarm(task);
    rt_ready_push(task);
    return task->cpu == rt_cpu_id() && task->prio < rt_cur->prio;
}

static u64 msg_deadline(u64 ticks)
{
    u64 deadline;

    if (ticks == RT_WAIT_FOREVER)
        return 0;
    deadline = rt_ticks + ticks;
    return deadline ? deadline : 1;
}

static bool msg_wait(rt_sem_t *sem, u64 deadline, u64 *daif)
{
    rt_task_t *task = rt_cur;

    if (deadline && (s64)(rt_ticks - deadline) >= 0)
        return false;
    task->wait_src = RT_WSRC_MSG;
    task->pend_deadline = deadline;
    task->pend_qh = &sem->wq_head;
    task->pend_qt = &sem->wq_tail;
    __atomic_store_n(&task->pend_owner, NULL, __ATOMIC_RELEASE);
    rt_wq_push(task->pend_qh, task->pend_qt, task);
    rt_rdy_leave(task, RT_BLOCK);
    rt_spin_unlock(&msg_lock, *daif);
    rt_sched();
    *daif = rt_spin_lock(&msg_lock);
    rt_pend_disarm(task);
    return true;
}

void rt_msg_timeout(rt_task_t *task)
{
    u64 d = rt_spin_lock(&msg_lock);

    if (task->wait_src == RT_WSRC_MSG && task->state == RT_BLOCK &&
        task->pend_deadline && (s64)(rt_ticks - task->pend_deadline) >= 0) {
        rt_timeout_unpend(task);
        rt_pend_disarm(task);
        rt_ready_push(task);
    }
    rt_spin_unlock(&msg_lock, d);
}

static bool channel_has_fd_requests(int chid)
{
    u32 i;

    for (i = 0; i < RT_MSGSLOT_MAX; i++)
        if (msgs[i].used && msgs[i].chid == chid &&
            msgs[i].state != MSG_REPLIED && (msgs[i].fd_io || msgs[i].fd_result))
            return true;
    for (i = 0; i < RT_OPEN_FILE_MAX; i++)
        if (fd_closes[i].used && fd_closes[i].chid == chid &&
            fd_closes[i].state != MSG_REPLIED)
            return true;
    return false;
}

static struct rt_msg *msg_alloc(void)
{
    u32 i;

    for (i = 0; i < RT_MSGSLOT_MAX; i++)
        if (!msgs[i].used)
            return &msgs[i];
    return NULL;
}

static bool msg_enqueue(struct rt_chan *ch, struct rt_msg *m)
{
    struct rt_msg **entry = &ch->queue;
    rt_task_t *receiver = ch->msgs.wq_head;

    while (*entry && (*entry)->sprio <= m->sprio)
        entry = &(*entry)->next;
    m->next = *entry;
    *entry = m;
    if (receiver && receiver->prio > m->sprio)
        __atomic_store_n(&receiver->prio, m->sprio, __ATOMIC_RELAXED);
    return msg_post(&ch->msgs);
}

static void q_remove(struct rt_chan *ch, struct rt_msg *m)
{
    struct rt_msg **entry = &ch->queue;

    while (*entry != m)
        entry = &(*entry)->next;
    *entry = m->next;
    ch->msgs.count--;
}

static void msg_init(struct rt_msg *m, struct rt_chan *ch)
{
    msg_zero(m, sizeof(*m));
    m->used = 1;
    m->chid = (int)(ch - chans) + 1;
    m->sender_pid = rt_cur->proc ? rt_cur->proc->pid : 0;
    m->sprio = rt_cur->prio;
}

static bool msg_queue_pulse(struct rt_chan *ch, s64 code, u64 value,
                            bool *resched)
{
    struct rt_msg *m = msg_alloc();

    if (!m)
        return false;
    msg_init(m, ch);
    m->is_pulse = 1;
    m->code = code;
    m->value = value;
    *resched = msg_enqueue(ch, m);
    return true;
}

long rt_msg_pulse(int coid, s64 code, u64 value)
{
    if (code == RT_PULSE_UNBLOCK)
        return -ES_EPERM;
    u64 d = rt_spin_lock(&msg_lock);
    struct rt_chan *ch = connection_channel(user_connection(coid));
    bool resched = false;
    long status = !ch ? -22 : (msg_queue_pulse(ch, code, value, &resched) ? 0 : -12);

    rt_spin_unlock(&msg_lock, d);
    if (resched)
        rt_sched();
    return status;
}

struct msg_files {
    struct rt_open_file *io, *result, *close;
    long status;
};

static struct msg_files msg_free(struct rt_msg *m)
{
    struct msg_files files = { m->fd_io, m->fd_result, m->fd_close, m->status };

    long_free(m->long_idx);
    m->used = 0;
    return files;
}

/*
 * The references left the message. Keep removal and release in a short
 * non-preemptible interval so task teardown cannot strand them.
 */
static void msg_unlock_and_put(struct msg_files files, u64 daif)
{
    rt_spin_unlock(&msg_lock, rt_daif_save());
    rt_open_file_put(files.io);
    rt_open_file_put(files.result);
    if (files.close)
        rt_open_file_closed(files.close, files.status);
    rt_daif_load(daif);
}

static struct msg_files msg_abandon(struct rt_msg *m)
{
    struct rt_chan *ch = &chans[m->chid - 1];

    m->sender = NULL;
    if (m->state == MSG_REPLIED || m->state == MSG_ORPHANED)
        return msg_free(m);
    if (m->fd_close || m->state == MSG_RECEIVED) {
        m->aborted = 1;
        if (!m->fd_close && (ch->flags & RT_CHF_UNBLOCK)) {
            bool resched;

            msg_queue_pulse(ch, RT_PULSE_UNBLOCK,
                            m->receipt,
                            &resched);
        }
        return (struct msg_files){0};
    }
    q_remove(ch, m);
    return msg_free(m);
}

static void msg_drop_receiver(struct rt_msg *m, rt_task_t *task, u64 *daif)
{
    if (!m->used || m->state != MSG_RECEIVED || m->receiver != task)
        return;
    m->receiver = NULL;
    m->state = MSG_REPLIED;
    m->status = -3;                 /* ESRCH: server task exited */
    if (m->aborted) {
        struct msg_files files = msg_free(m);

        msg_unlock_and_put(files, *daif);
        *daif = rt_spin_lock(&msg_lock);
    } else {
        msg_post(&m->reply_sem);
    }
}

void rt_msg_abandon_task(rt_task_t *task)
{
    struct msg_files files = {0};
    u64 daif = rt_daif_save();
    u64 d = rt_spin_lock(&msg_lock);
    u32 i;

    if (task->wait_src == RT_WSRC_MSG && task->pend_qh) {
        rt_timeout_unpend(task);
        rt_pend_disarm(task);
    }
    for (i = 0; i < RT_MSGSLOT_MAX; i++) {
        if (msgs[i].used && msgs[i].sender == task)
            files = msg_abandon(&msgs[i]);
        msg_drop_receiver(&msgs[i], task, &d);
    }
    for (i = 0; i < RT_OPEN_FILE_MAX; i++) {
        if (fd_closes[i].used && fd_closes[i].sender == task)
            files = msg_abandon(&fd_closes[i]);
        msg_drop_receiver(&fd_closes[i], task, &d);
    }
    msg_unlock_and_put(files, d);
    rt_daif_load(daif);
}

static long msg_wait_reply(struct rt_msg *m, void *buf, u32 len, u64 ticks,
                           u32 *copied, u64 d)
{
    u64 deadline = msg_deadline(ticks);
    struct msg_files files;
    long status;

    while (m->state != MSG_REPLIED) {
        if (ticks && msg_wait(&m->reply_sem, deadline, &d))
            continue;
        files = msg_abandon(m);
        msg_unlock_and_put(files, d);
        return -110;
    }
    if (len > m->rlen)
        len = m->rlen;
    if (len)
        msg_copy(buf, m->rdata, len);
    if (copied)
        *copied = len;
    status = m->status;
    files = msg_free(m);
    msg_unlock_and_put(files, d);
    return status;
}

static long msg_send(int coid, const void *sbuf, u32 slen,
                     void *rbuf, u32 rlen, u64 ticks, u32 from_user, u32 *copied,
                     struct rt_open_file *file, struct rt_open_file *result)
{
    u64 d = rt_spin_lock(&msg_lock);
    struct rt_chan *ch = connection_channel(from_user ? user_connection(coid) : coid);
    struct rt_msg *m;
    long error = -22;

    if (!ch || slen > RT_MSG_LONG || rlen > RT_MSG_BYTES)
        goto fail;
    error = -11;
    m = msg_alloc();
    if (!m)
        goto fail;
    msg_init(m, ch);
    m->receipt = ((++last_receipt & ((1ULL << 58) - 1)) << 4) |
                 ((u64)(m - msgs) + 1);
    m->sender = rt_cur;
    m->from_user = from_user;
    m->len = slen;
    if (slen > RT_MSG_BYTES) {
        m->long_idx = long_alloc();
        if (!m->long_idx) {
            m->used = 0;
            error = -12;
            goto fail;
        }
        msg_copy(long_bufs[m->long_idx - 1], sbuf, slen);
    } else if (slen) {
        msg_copy(m->data, sbuf, slen);
    }
    m->fd_io = file;
    m->fd_result = result;
    rt_open_file_get(file);
    rt_open_file_get(result);
    if (msg_enqueue(ch, m) && ticks == 0) {
        rt_spin_unlock(&msg_lock, d);
        rt_sched();
        d = rt_spin_lock(&msg_lock);
    }
    return msg_wait_reply(m, rbuf, rlen, ticks, copied, d);
fail:
    rt_spin_unlock(&msg_lock, d);
    return error;
}

long rt_msg_send(int coid, const void *sbuf, u32 slen,
                 void *rbuf, u32 rlen, u64 ticks)
{
    return msg_send(coid, sbuf, slen, rbuf, rlen, ticks, 0, NULL, NULL, NULL);
}

long rt_msg_send_user(int coid, const void *sbuf, u32 slen,
                      void *rbuf, u32 rlen, u64 ticks, u32 *copied)
{
    return msg_send(coid, sbuf, slen, rbuf, rlen, ticks, 1, copied, NULL, NULL);
}

long rt_msg_send_fd(struct rt_open_file *file, struct rt_open_file *result,
                    const struct rt_fdreq *req, void *reply, u32 len, u64 ticks)
{
    int coid = file ? file->coid : result->coid;

    return msg_send(coid, req, sizeof(*req), reply, len, ticks, 0, NULL, file, result);
}

/*
 * Ordinary reply IDs retain their original encoding. CLOSE uses an
 * independent slot plus a sequence number so it survives file-slot ABA.
 */
#define FD_CLOSE_RCVID (1ULL << 62)
#define FD_CLOSE_SLOT_MASK 0xFFu
_Static_assert(RT_OPEN_FILE_MAX <= FD_CLOSE_SLOT_MASK + 1u, "CLOSE reply ID slot");
static u64 close_serial;

long rt_msg_close_fd(struct rt_open_file *file, u32 slot, bool wait, u64 daif)
{
    struct rt_fdreq req;
    u64 d = rt_spin_lock(&msg_lock);
    struct rt_chan *ch = connection_channel(file->coid);
    struct rt_msg *m = &fd_closes[slot];
    if (!ch) {
        rt_spin_unlock(&msg_lock, d);
        rt_open_file_closed(file, -3);
        rt_daif_load(daif);
        return -3;
    }
    msg_zero(&req, sizeof(req));
    req.op = RT_FDOP_CLOSE;
    req.ocb = file->ocb;
    msg_init(m, ch);
    m->fd_close = file;
    m->value = FD_CLOSE_RCVID | ((++close_serial & ((1ULL << 54) - 1)) << 8) | slot;
    m->aborted = !wait;
    m->sender = wait ? rt_cur : NULL;
    m->len = sizeof(req);
    msg_copy(m->data, &req, sizeof(req));
    msg_enqueue(ch, m);
    if (wait)
        return msg_wait_reply(m, NULL, 0, 50u, NULL, daif);
    rt_spin_unlock(&msg_lock, daif);
    return 0;
}

static u64 msg_rcvid(const struct rt_msg *m)
{
    if (m->fd_close)
        return m->value;
    return m->receipt;
}

static struct rt_msg *msg_lookup(int chid, u64 rcvid)
{
    struct rt_msg *m;
    u32 slot;

    if (rcvid & FD_CLOSE_RCVID) {
        slot = (u32)rcvid & FD_CLOSE_SLOT_MASK;
        if (slot >= RT_OPEN_FILE_MAX)
            return NULL;
        m = &fd_closes[slot];
    } else {
        slot = (u32)(rcvid & 0xFULL) - 1;
        if (slot >= RT_MSGSLOT_MAX)
            return NULL;
        m = &msgs[slot];
    }
    if (!m->used || m->state != MSG_RECEIVED || m->chid != chid ||
        m->receiver != rt_cur || msg_rcvid(m) != rcvid)
        return NULL;
    return m;
}

long rt_msg_recv(int chid, void *buf, u32 buflen, u64 ticks,
                struct rt_recvinfo *info)
{
    struct rt_chan *ch;
    struct rt_msg *m;
    u64 d, generation, deadline = msg_deadline(ticks);
    long status = -22;

    d = rt_spin_lock(&msg_lock);
    chid = channel_slot(chid);
    if (!chid)
        goto out;
    ch = &chans[chid - 1];
    generation = ch->generation;
    while (ch->used && ch->generation == generation && !ch->queue) {
        if (ticks && msg_wait(&ch->msgs, deadline, &d))
            continue;
        status = -110;
        goto out;
    }
    if (!ch->used || ch->generation != generation)
        goto out;
    m = ch->queue;
    q_remove(ch, m);
    m->state = MSG_RECEIVED;
    m->receiver = rt_cur;
    if (info) {
        info->rcvid = m->is_pulse ? 0 : msg_rcvid(m);
        info->len = m->len;
        info->from_user = m->from_user;
        info->code = m->code;
        info->value = m->is_pulse ? m->value : 0;
    }
    if (!m->is_pulse && m->len && buflen) {
        u32 n = buflen < m->len ? buflen : m->len;

        msg_copy(buf, m->long_idx ? long_bufs[m->long_idx - 1] : m->data, n);
    }
    if (m->is_pulse)
        m->used = 0;
    status = 0;
out:
    rt_spin_unlock(&msg_lock, d);
    return status;
}

long rt_msg_reply(int chid, u64 rcvid, const void *rbuf, u32 rlen, long status)
{
    struct msg_files files = {0};
    struct rt_msg *m;
    u64 d;
    bool resched = false;

    if (rlen > RT_MSG_BYTES)
        return -22;
    d = rt_spin_lock(&msg_lock);
    m = msg_lookup(channel_slot(chid), rcvid);
    if (!m) {
        rt_spin_unlock(&msg_lock, d);
        return -3;
    }
    if (m->fd_result && status >= 0) {
        m->fd_result->ocb = (u32)status;
        m->fd_result->opened = true;
    }
    m->status = status;
    m->receiver = NULL;
    m->state = MSG_REPLIED;
    if (m->aborted) {
        files = msg_free(m);
    } else {
        m->rlen = rlen;
        if (rlen)
            msg_copy(m->rdata, rbuf, rlen);
        resched = msg_post(&m->reply_sem);
    }
    rt_pi_refresh(rt_cur, RT_NPRIO);
    msg_unlock_and_put(files, d);
    if (resched)
        rt_sched();
    return 0;
}

long rt_msg_read(int chid, u64 rcvid, u64 off, void *buf, u32 len)
{
    u64 d = rt_spin_lock(&msg_lock);
    struct rt_msg *m = msg_lookup(channel_slot(chid), rcvid);
    long status = -3;

    if (m) {
        status = 0;
        if (off < m->len) {
            if (len > m->len - off)
                len = (u32)(m->len - off);
            msg_copy(buf, m->long_idx ? &long_bufs[m->long_idx - 1][off]
                                    : &m->data[off], len);
            status = len;
        }
    }
    rt_spin_unlock(&msg_lock, d);
    return status;
}

static long srv_recv1(int chid, char *buf,
                     struct rt_recvinfo *ri, u64 ticks);

void rt_msg_long_server(void *arg)
{
    int chid = channel_create(0, NULL, true);
    char head[RT_MSG_BYTES];
    char half[512];
    struct rt_recvinfo ri;
    u32 i, ok = 1;
    long n1, n2;

    (void)arg;
    if (chid > 0 && rt_msg_name_attach("/ipc/long", chid) == 0) {
        if (srv_recv1(chid, head, &ri, 300) == 0 && ri.rcvid != 0) {
            rt_puts_u64("long: got len=", (u64)ri.len, "\n");
            if (ri.len != 1024)
                ok = 0;
            n1 = rt_msg_read(chid, ri.rcvid, 0, half, 512);
            for (i = 0; i < 512; i++)
                if (half[i] != (char)(u8)(i & 0xFF))
                    ok = 0;
            n2 = rt_msg_read(chid, ri.rcvid, 512, half, 512);
            for (i = 0; i < 512; i++)
                if (half[i] != (char)(u8)((512 + i) & 0xFF))
                    ok = 0;
            if (n1 == 512 && n2 == 512 && ok) {
                rt_puts("long: 1024B via long slot ok\n");
                rt_puts("long: msg_read mirror ok\n");
            } else {
                rt_puts("long: mirror FAIL\n");
            }
            rt_msg_reply(chid, ri.rcvid, NULL, 0, ok ? 42 : -1);
        }
        rt_msg_name_detach("/ipc/long");
        rt_msg_ch_destroy(chid);
    }
    return;
}

static long srv_recv1(int chid, char *buf,
                      struct rt_recvinfo *ri, u64 ticks)
{
    return rt_msg_recv(chid, buf, RT_MSG_BYTES, ticks, ri);
}

void rt_msg_demo_server(void *arg)
{
    int chid = channel_create(0, NULL, true);
    char buf[RT_MSG_BYTES];
    struct rt_recvinfo ri;
    long v = 0, rv;

    (void)arg;
    if (chid > 0 && rt_msg_name_attach("/ipc/demo", chid) == 0) {
        if (srv_recv1(chid, buf, &ri, 200) == 0 && ri.rcvid) {
            v = *(long *)buf;
            rv = v + 1;
            rt_msg_reply(chid, ri.rcvid, &rv, sizeof(rv), 0);
        }
        rt_msg_name_detach("/ipc/demo");
    }
    if (chid > 0)
        rt_msg_ch_destroy(chid);
}

void rt_msg_demo_spinner(void *arg)
{
    u64 until = rt_ticks + (u64)(unsigned long)arg;

    while ((long long)(until - rt_ticks) > 0) {
        u64 t = rt_ticks;

        while (rt_ticks == t)
            ;
        rt_sleep_ticks(1);
    }
}

void rt_msg_pulse_server(void *arg)
{
    int chid = channel_create(0, NULL, true);
    char buf[RT_MSG_BYTES];
    struct rt_recvinfo ri;
    u64 sum = 0;
    u32 got = 0;

    (void)arg;
    if (chid > 0 && rt_msg_name_attach("/ipc/pulse", chid) == 0) {
        while (got < 5) {
            if (srv_recv1(chid, buf, &ri, 300) != 0)
                break;
            if (ri.rcvid == 0) {
                sum += (u64)ri.code;
                got++;
            }
        }
        rt_msg_name_detach("/ipc/pulse");
        rt_puts_u64("pulse: drained ", (u64)got, " sum=");
        rt_puts_u64("", sum, "\n");
    }
    if (chid > 0)
        rt_msg_ch_destroy(chid);
}

void rt_msg_abort_server(void *arg)
{
    int chid = channel_create(RT_CHF_UNBLOCK, NULL, true);
    char buf[RT_MSG_BYTES];
    struct rt_recvinfo ri;
    u64 held = 0;

    (void)arg;
    if (chid > 0 && rt_msg_name_attach("/ipc/abort", chid) == 0) {
        if (srv_recv1(chid, buf, &ri, 300) == 0 && ri.rcvid)
            held = ri.rcvid;
        if (held && srv_recv1(chid, buf, &ri, 300) == 0 &&
            ri.rcvid == 0 && ri.code == RT_PULSE_UNBLOCK) {
            rt_puts_hex("abort: unblock pulse value=0x", ri.value,
                        "\n");
            rt_msg_reply(chid, held, buf, 0, -3);
        }
        rt_msg_name_detach("/ipc/abort");
    }
    if (chid > 0)
        rt_msg_ch_destroy(chid);
}
