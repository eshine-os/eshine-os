/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"

/* 站三十:三段消息 IPC(Send-Recv-Reply)——微内核同步消息传递
 * 机制的自实现:通道(到达面=站 17 信号量的
 * 阻塞/超时机器)+coid 连接实体+引用计数(六差距①)+优先级序到达
 * 队列+优先级传播(六差距②,发送者阻塞→提权阻塞中的接收者,
 * 发送者优先级继承;还原锚=base_prio,与站 18B PI 同律)+
 * abort 超时面(未收走=直接撤+ETIMEDOUT;已收走=递 UNBLOCK 脉冲
 * 予服务器,UNBLOCK 通知脉冲;CHF_UNBLOCK 门控=通道 flags 体系
 * 之首面)+命名登记(六差距④:层级路径分段比较;真层级树=站 31)
 * +脉冲(8B code+value 异步不阻塞,rcvid=0;系统码负/用户码≥0)。
 *
 * v0 中继与边界(诚实入档):消息 ≤64B 走内核槽中继——每拷贝都
 * 发生在对应进程的 SVC 语境,零跨址空间 VA 访问;长消息映射
 * /fast 寄存器路径/单拷贝共享窗=跨址空间/跨 VM 优化面,
 * 站 31(用户态 server)/跨 VM 站后议;iov 同理。事件绑定族
 * (六差距⑤)的 v0 面=msg_pulse(coid) 即 SIGEV_PULSE 形,
 * ionotify/扩展位后议。 */

static struct rt_chan chans[RT_CH_MAX];
static unsigned long msg_lock;
static struct rt_conn conns[RT_CONN_MAX];
static struct rt_msg msgs[RT_MSGSLOT_MAX];
/* Final CLOSE has admission capacity even when all ordinary slots are busy. */
static struct rt_msg fd_closes[RT_OPEN_FILE_MAX];

enum { MSG_QUEUED, MSG_RECEIVED, MSG_REPLIED, MSG_ORPHANED };

static bool channel_has_fd_requests(int chid);
static bool msg_post(rt_sem_t *sem);
static struct rt_name names[RT_NAME_MAX];

/* 站37:长槽池——>64B 消息拷入内核缓冲("≤1024B 短消息
 * 拷缓冲"形状;>1024B 映射形=后弧)。生命周期=消息本尊:归还
 * 三口即所有 used=0 位(sender 正常醒/abort 未收走直接撤/reply
 * 见 aborted 静默收尾)——拷槽进/槽出,MsgRead 镜像收后按偏移
 * 再读所持(延迟访问),全程不重拷。 */
static u8   long_used[RT_MSGLONG_MAX];
static char long_bufs[RT_MSGLONG_MAX][RT_MSG_LONG];

static u32 long_alloc(void)
{
    u32 i;

    for (i = 0; i < RT_MSGLONG_MAX; i++)
        if (!long_used[i]) {
            long_used[i] = 1;
            return i + 1;            /* 1 基:0=无(m.零初始化友好) */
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

/* ---- 通道面 ---- */

int rt_msg_ch_create(u32 flags)
{
    u64 d = rt_spin_lock(&msg_lock);
    u32 i;

    /* Claim and initialize one slot before another creator can select it. */
    for (i = 0; i < RT_CH_MAX; i++) {
        if (!chans[i].used) {
            u64 generation = chans[i].generation + 1;

            msg_zero(&chans[i], sizeof(chans[i]));
            chans[i].generation = generation;
            chans[i].flags = flags;
            chans[i].owner_pid = rt_cur->proc ? rt_cur->proc->pid : 0;
            rt_sem_init(&chans[i].msgs, 0);
            chans[i].used = 1;
            rt_spin_unlock(&msg_lock, d);
            return (int)i + 1;          /* chid 1..N(0=非法) */
        }
    }
    rt_spin_unlock(&msg_lock, d);
    return -12;                        /* -ENOMEM */
}

int rt_msg_ch_destroy(int chid)
{
    struct rt_chan *ch;
    u64 d;

    if (chid <= 0 || (u32)chid > RT_CH_MAX)
        return -22;
    d = rt_spin_lock(&msg_lock);
    ch = &chans[chid - 1];
    if (!ch->used) {
        rt_spin_unlock(&msg_lock, d);
        return -22;
    }
    /* Preserve ordinary channel destruction and client deadlines.
     * FD requests must finish before this channel can be recycled. */
    if (channel_has_fd_requests(chid)) {
        rt_spin_unlock(&msg_lock, d);
        return -16;                /* EBUSY */
    }
    for (u32 i = 0; i < RT_MSGSLOT_MAX; i++) {
        struct rt_msg *m = &msgs[i];

        if (!m->used || m->chid != chid || m->state == MSG_REPLIED)
            continue;
        if (m->sender) {
            m->receiver = NULL;
            m->state = MSG_ORPHANED;
        } else {
            long_free(m->long_idx);
            m->used = 0;
        }
    }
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

static int conn_attach_locked(int chid)
{
    struct rt_chan *ch;
    u32 i;

    if (chid <= 0 || (u32)chid > RT_CH_MAX || !chans[chid - 1].used)
        return -22;
    ch = &chans[chid - 1];
    for (i = 0; i < RT_CONN_MAX; i++) {
        if (!conns[i].used) {
            conns[i] = (struct rt_conn){
                .used = 1, .refcnt = 1, .chid = chid,
                .owner_pid = rt_cur->proc ? rt_cur->proc->pid : 0,
                .generation = ch->generation,
            };
            return (int)i + 1;
        }
    }
    for (i = 0; i < RT_CONN_MAX; i++) {
        if (conns[i].used && conns[i].chid == chid &&
            conns[i].generation == ch->generation) {
            conns[i].refcnt++;
            return (int)i + 1;
        }
    }
    return -12;
}

int rt_msg_conn_attach(int chid)
{
    u64 d = rt_spin_lock(&msg_lock);
    int coid = conn_attach_locked(chid);

    rt_spin_unlock(&msg_lock, d);
    return coid;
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

/* ---- 命名面(六差距④:层级路径分段比较;平表=站内尺度) ---- */

static int name_cmp(const char *a, const char *b)
{
    /* 分段比较:逐 segment 精确匹配,杜绝前缀误中("/ipc/dem" 不中
     * "/ipc/demo");相较平表线性 strcmp 的层级化路由修正在此。 */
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

    while (p[n] && n < RT_NAME_PATH)
        n++;
    return p[n] == '\0' && n > 0 && p[0] == '/';
}

int rt_msg_name_attach(const char *path, int chid)
{
    u64 d = rt_spin_lock(&msg_lock);
    int ret = -22;
    u32 i, j;

    if (!name_len_ok(path) ||
        chid <= 0 || (u32)chid > RT_CH_MAX || !chans[chid - 1].used)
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

int rt_msg_name_detach(const char *path)
{
    u64 d = rt_spin_lock(&msg_lock);
    int ret = -2;
    u32 i;

    for (i = 0; i < RT_NAME_MAX; i++)
        if (names[i].used && name_cmp(names[i].path, path) == 0) {
            names[i].used = 0;
            ret = 0;
            break;
        }
    rt_spin_unlock(&msg_lock, d);
    return ret;
}

int rt_msg_name_open(const char *path)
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

            if (chans[chid - 1].generation == names[i].generation)
                coid = conn_attach_locked(chid);
            break;
        }
    rt_spin_unlock(&msg_lock, d);
    return coid;
}

/* 站50:前缀路由——深径未挂者按最长前缀寻径("/proc/meminfo" ->
 * "/proc");精确命中优先(自全长起逐级截短到根);服务器收 OPEN 带
 * 全径自解析子径。命中=路由归属,不命中=调用方原回退(ramfs 元名),
 * 既有语义不动。 */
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
        return -36;                   /* -ENAMETOOLONG */
    for (;;) {
        int coid = rt_msg_name_open(pre);

        if (coid >= 0)
            return coid;
        while (n > 1 && pre[n - 1] != '/')
            n--;
        if (n <= 1)
            return -2;               /* 到根皆无主 */
        n--;                         /* 截去尾段(含 '/') */
        pre[n] = '\0';
    }
}

/* The IPC lock serializes queue ownership, reply and timeout. Waiters
 * arm under that lock and drop it before calling the scheduler. */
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
        receiver->prio = m->sprio;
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
    u64 d = rt_spin_lock(&msg_lock);
    struct rt_chan *ch = connection_channel(coid);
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

/* The references left the message. Keep removal and release in a
 * short non-preemptible interval so task teardown cannot strand them. */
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
                            ((u64)m->chid << 4) | ((u64)(m - msgs) + 1),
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
    struct rt_chan *ch = connection_channel(coid);
    struct rt_msg *m;
    long error = -22;

    if (!ch || slen > RT_MSG_LONG || rlen > RT_MSG_BYTES)
        goto fail;
    error = -11;
    m = msg_alloc();
    if (!m)
        goto fail;
    msg_init(m, ch);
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

/* Ordinary reply IDs retain their original encoding. CLOSE uses an
 * independent slot plus a sequence number so it survives file-slot ABA. */
#define FD_CLOSE_RCVID (1ULL << 62)
#define FD_CLOSE_SLOT_MASK 0x7Fu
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
    m->value = FD_CLOSE_RCVID | ((++close_serial & ((1ULL << 55) - 1)) << 7) | slot;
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
    return ((u64)m->chid << 4) | ((u64)(m - msgs) + 1);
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
        msg_rcvid(m) != rcvid)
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

    if (chid <= 0 || (u32)chid > RT_CH_MAX)
        return -22;
    ch = &chans[chid - 1];
    d = rt_spin_lock(&msg_lock);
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

    if (chid <= 0 || (u32)chid > RT_CH_MAX || rlen > RT_MSG_BYTES)
        return -22;
    d = rt_spin_lock(&msg_lock);
    m = msg_lookup(chid, rcvid);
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
    if (rt_cur->prio < rt_cur->base_prio)
        rt_cur->prio = rt_cur->base_prio;
    msg_unlock_and_put(files, d);
    if (resched)
        rt_sched();
    return 0;
}

long rt_msg_read(int chid, u64 rcvid, u64 off, void *buf, u32 len)
{
    u64 d = rt_spin_lock(&msg_lock);
    struct rt_msg *m = msg_lookup(chid, rcvid);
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

/* ---- demo 体(sys_demo 蹦床 spawn;服务器=内核任务直调本层) ----
 * 站37 长消息服务器:收 1024B(len>64 自动走长槽),msg_read 两段
 * 512B 镜像验图案,回执 42(收后按偏移再读所持=MsgRead 延迟访问)。 */
void rt_msg_long_server(void *arg)
{
    int chid = rt_msg_ch_create(0);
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
            /* MsgRead 镜像:收后按偏移两段再读(不重拷,槽在) */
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
    /* 单发单收即收场:服务器任务自行退场(task exit 池回收) */
}

/* ---- 旧 demo 体 ----
 * 三案:ipc=三段全链+优先级传播实证;pulse=异步脉冲 5 连发;
 * abort=发送者超时先走+UNBLOCK 脉冲(服务端解阻塞通知)。 */

static long srv_recv1(int chid, char *buf,
                      struct rt_recvinfo *ri, u64 ticks)
{
    return rt_msg_recv(chid, buf, RT_MSG_BYTES, ticks, ri);
}

/* ipcdemo 服务器:建道+挂名+收一答一(v+1)+还原收场 */
void rt_msg_demo_server(void *arg)
{
    int chid = rt_msg_ch_create(0);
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

/* 占先干扰:窗内 1 拍自旋+1 拍睡的占空循环(不给服务器让路就
 * 永远轮不到——提权让 recv 者越它而行,传播的活证面) */
void rt_msg_demo_spinner(void *arg)
{
    u64 until = rt_ticks + (u64)(unsigned long)arg;

    while ((long long)(until - rt_ticks) > 0) {
        u64 t = rt_ticks;

        while (rt_ticks == t)
            ;                          /* 1 拍自旋 */
        rt_sleep_ticks(1);             /* 1 拍睡:服务器(20)得隙起立 */
    }
}

/* pulsedemo 服务器:挂名+排 5 脉冲+总和自证后收场 */
void rt_msg_pulse_server(void *arg)
{
    int chid = rt_msg_ch_create(0);
    char buf[RT_MSG_BYTES];
    struct rt_recvinfo ri;
    u64 sum = 0;
    u32 got = 0;

    (void)arg;
    if (chid > 0 && rt_msg_name_attach("/ipc/pulse", chid) == 0) {
        while (got < 5) {
            if (srv_recv1(chid, buf, &ri, 300) != 0)
                break;                 /* 超时:脉冲失窃,提前收场 */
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

/* abortdemo 服务器:挂名(CHF_UNBLOCK)+收下不发(持)+再收
 * UNBLOCK 脉冲(rcvid=0, code=-1,value=被持 rcvid)+礼貌 REPLY
 * 收尾槽+自证收场 */
void rt_msg_abort_server(void *arg)
{
    int chid = rt_msg_ch_create(RT_CHF_UNBLOCK);
    char buf[RT_MSG_BYTES];
    struct rt_recvinfo ri;
    u64 held = 0;

    (void)arg;
    if (chid > 0 && rt_msg_name_attach("/ipc/abort", chid) == 0) {
        if (srv_recv1(chid, buf, &ri, 300) == 0 && ri.rcvid)
            held = ri.rcvid;           /* 收下,故意不发(客户在等) */
        if (held && srv_recv1(chid, buf, &ri, 300) == 0 &&
            ri.rcvid == 0 && ri.code == RT_PULSE_UNBLOCK) {
            rt_puts_hex("abort: unblock pulse value=0x", ri.value,
                        "\n");
            rt_msg_reply(chid, held, buf, 0, -3);   /* 礼貌收尾槽 */
        }
        rt_msg_name_detach("/ipc/abort");
    }
    if (chid > 0)
        rt_msg_ch_destroy(chid);
}
