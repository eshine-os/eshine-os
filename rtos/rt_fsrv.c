/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"

/* 站三十一:server+rootfs——fd=通道三元组与用户态服务的会合。
 * 微内核资源服务基线(fdtable 与消息通道的会合点/用户态 resmgr
 * 模型/开机链)的自实现:
 *
 *   FD slots and in-flight IPC share a kernel open description.
 *   Each description owns a connection reference and the server's OCB.
 *   The final reference queues one CLOSE, which retires both resources.
 *
 *   The wire request remains {op,a,ocb,rsv,data[44]}. The status and
 *   optional reply data carry the result.
 *
 *   服务器 v0=内核任务直调 IPC 层(壳=EL0 用户客户端;"用户态
 *   server"二进制=站 33 musl 弧)。开机链=固定序列 tty->ramfs->pm
 *   (PM 启动固定序列,协商位留待后续扩展):
 *   壳(5)先跑打横幅后阻塞,服务器(8)同优先级 FIFO 逐个起立
 *   挂名,PM 的 open 一次即中。
 *
 * rootfs=cpio(newc) 归档,构建期 tools/gen_ramfs.py 打包
 * tools/ramfs 树,rtos/ramfs.S .incbin 内嵌内核 .rodata(用户窗
 * 不可见——文件内容只经三段消息送达,这正是 fd=通道三元组
 * 的本义)。ramfs 服务器开机解析索引(PNODE)+逐路径挂名。 */

/* 站37:fd wire 契约(RT_FDOP 族+rt_fdreq+窗常量)移驻
 * rtos.h——跨文件契约(pipesrv 同吃);本文件沿用,
 * SRV_TICKS 与 CLOSE_TICKS 及 ocb 池仍驻此。 */

#define SRV_TICKS       100u   /* fd 层趟输窗(拍) */
#define CLOSE_TICKS     50u    /* narrower timeout for metadata requests */
#define SRV_OCB_MAX     8u     /* POCB 池(tty+ramfs 共表;stdio 独占 3,
                                * motd/version 并开即贴 4 上限,放宽余量) */

/* ---- 通用小件(freestanding,无 libc) ---- */

void fd_zero(void *dst, u32 n)     /* 站57 起跨文件共享(rt_sock.c 同吃) */
{
    char *d = dst;

    while (n--)
        *d++ = 0;
}

/* ---- POCB:每打开控制块(引用计数;通道打开控制块) ---- */

struct srv_ocb {
    u32 used;
    u32 refcnt;
    u32 node;                  /* ramfs:节点号;tty 恒 0 */
    u32 off;                   /* ramfs:文件位置(每打开态) */
};

static struct srv_ocb ocbs[SRV_OCB_MAX];

static int ocb_alloc(u32 node)
{
    u32 i;

    for (i = 0; i < SRV_OCB_MAX; i++) {
        if (!ocbs[i].used) {
            ocbs[i].used = 1;
            ocbs[i].refcnt = 1;
            ocbs[i].node = node;
            ocbs[i].off = 0;
            return (int)i + 1;         /* 1..N(0=非法) */
        }
    }
    return -12;
}

static struct srv_ocb *ocb_get(int id)
{
    if (id <= 0 || (u32)id > SRV_OCB_MAX || !ocbs[id - 1].used)
        return NULL;
    return &ocbs[id - 1];
}

static int ocb_ref(int id)
{
    struct srv_ocb *o = ocb_get(id);

    if (!o)
        return -22;
    o->refcnt++;
    return 0;
}

static int ocb_release(int id)
{
    struct srv_ocb *o = ocb_get(id);

    if (!o)
        return -22;
    if (--o->refcnt == 0)
        o->used = 0;
    return 0;
}

/* ---- tty 服务器(/dev/tty):字符设备 resmgr 面 ----
 * WRITE->rt_puts_n 落串口(fdwrite(1,..) 的全链);OPEN/DUP/CLOSE=
 * ocb 簿记;READ=v0 恒 EOF(stdin 走原始 sys_read 字符面)。 */

static void srv_tty(void *arg)
{
    struct rt_fdreq req;
    struct rt_recvinfo ri;
    int chid;
    long r;

    (void)arg;
    chid = rt_msg_ch_create(0);
    if (chid <= 0)
        return;
    if (rt_msg_name_attach("/dev/tty", chid) != 0) {
        rt_msg_ch_destroy(chid);
        return;
    }
    for (;;) {
        if (rt_msg_recv(chid, &req, sizeof(req), RT_WAIT_FOREVER, &ri) != 0)
            continue;                   /* 保守窗重臂(FOREVER 恒不达) */
        if (ri.rcvid == 0)
            continue;                   /* 脉冲面 v0 丢弃(记档) */
        switch (req.op) {
        case RT_FDOP_OPEN:
            r = (long)ocb_alloc(0);
            break;
        case RT_FDOP_WRITE: {
            u32 n = req.a > RT_FD_DATA ? RT_FD_DATA : req.a;

            rt_puts_n(req.data, n);     /* fd->通道->resmgr->串口 */
            r = (long)n;
            break;
        }
        case RT_FDOP_READ:
            r = 0;                      /* 恒 EOF(v0 边界诚实记档) */
            break;
        case RT_FDOP_CLOSE:
            r = ocb_release((int)req.ocb);
            break;
        case RT_FDOP_DUP:
            r = ocb_ref((int)req.ocb);
            break;
        case RT_FDOP_SEEK:
            r = -22;                   /* 字符面无 seek(ESPIPE 意) */
            break;
        case RT_FDOP_STAT:            /* 站40:mode<<32|size(字符面) */
            r = ((long)0x2190u) << 32;
            break;
        case RT_FDOP_POLL:            /* 站43:可读=串口 RX 环非空 */
            r = rt_rx_pending() ? 1 : 0;
            break;
        default:
            r = -22;
        }
        rt_msg_reply(chid, ri.rcvid, NULL, 0, r);
    }
}

/* ---- ramfs 服务器:cpio(newc)解析+逐路径挂名+OPEN/READ/CLOSE ----
 * PNODE=静态索引(路径/数据偏移/尺寸);POCB=ocb{node,off}。
 * 归档名存相对名(cpio 通例),挂名补前导 '/'(name_attach 契约)。 */

extern const char rt_ramfs_start[];    /* rtos/ramfs.S(.incbin) */
extern const char rt_ramfs_end[];

#define RF_NODE_MAX 24u     /* 站64 算账放宽(站31 ocb 池同律):boot 14
                             * +core.<pid>(崩溃落盘;同 pid 覆写复用,
                             * 门禁全跑=crashdemo/sigq 两 pid 面)+
                             * 服务文件(slog.z/wrdemo create);16 恰满
                             * 把 wrdemo 顶成 create FAIL(冒烟电池门级
                             * 抓获)。 */

struct rf_node {
    char path[48];                      /* 挂名形(含前导 '/') */
    u32 off;                            /* 数据偏移(自归档基) */
    u32 size;                           /* 当前长(cow 追加随之长) */
    u32 cow;                            /* 站39:写时复制页 PA(0=rodata
                                         * 后备);死节点=path[0]==0 */
};

static struct rf_node rf_nodes[RF_NODE_MAX];
static u32 rf_nnode;

static u32 rf_hex8(const char *p)
{
    u32 v = 0, i;

    for (i = 0; i < 8; i++) {
        char c = p[i];
        u32 d;

        if (c >= '0' && c <= '9')
            d = (u32)(c - '0');
        else if (c >= 'A' && c <= 'F')
            d = (u32)(c - 'A' + 10);
        else if (c >= 'a' && c <= 'f')
            d = (u32)(c - 'a' + 10);
        else
            return 0;                   /* 野域按 0:走查自然停卷 */
        v = (v << 4) | d;
    }
    return v;
}

static u32 rf_align4(u32 x)
{
    return (x + 3u) & ~3u;
}

static void rf_parse(void)
{
    const char *base = rt_ramfs_start;
    u32 total = (u32)(rt_ramfs_end - rt_ramfs_start);
    u32 pos = 0;

    while (pos + 110 <= total && rf_nnode < RF_NODE_MAX) {
        const char *p = base + pos;
        u32 filesize, namesize, dataoff;
        const char *name;
        struct rf_node *n;
        u32 k;

        if (p[0] != '0' || p[1] != '7' || p[2] != '0' ||
            p[3] != '7' || p[4] != '0' || p[5] != '1')
            break;                      /* 魔数不继:卷止(诚实停) */
        filesize = rf_hex8(p + 54);     /* 域 6 filesize@54 */
        namesize = rf_hex8(p + 94);    /* 域 11 namesize@94 */
        if (namesize == 0 || namesize > 60)
            break;                      /* 野条目:停卷 */
        name = p + 110;
        if (pos + 110 + namesize > total)
            break;
        if (name[0] == 'T' && name[1] == 'R' && name[2] == 'A' &&
            name[3] == 'I' && name[4] == 'L' && name[5] == 'E' &&
            name[6] == 'R' && filesize == 0)
            break;                      /* TRAILER!!!:收卷 */
        dataoff = rf_align4(pos + 110 + namesize);
        if (dataoff + filesize > total)
            break;
        /* 挂名形路径须含前导 '/' 且收进节点窗:超长条目跳过
         * (不注册=查名不中,诚实的不可服务面)。 */
        if (1u + (namesize - 1u) + 1u > sizeof(rf_nodes[0].path)) {
            pos = rf_align4(dataoff + filesize);
            continue;
        }
        n = &rf_nodes[rf_nnode++];
        n->path[0] = '/';
        for (k = 0; k + 1 < namesize; k++)
            n->path[1 + k] = name[k];
        n->path[namesize] = '\0';
        n->off = dataoff;
        n->size = filesize;
        n->cow = 0;
        pos = rf_align4(dataoff + filesize);
    }
}

static int rf_find(const char *path)
{
    u32 i, j;

    for (i = 0; i < rf_nnode; i++) {
        const char *b = rf_nodes[i].path;

        if (!b[0])
            continue;                   /* 站39:死节点(已 unlink) */
        for (j = 0; j < RT_FD_DATA; j++) {
            if (path[j] != b[j])
                break;
            if (path[j] == '\0')
                return (int)i;
        }
    }
    return -2;                          /* -ENOENT */
}

/* ---- 站四十:目录前缀柄(openat("/etc") 面) ----
 * 设计原则:名空间归服务器——目录不是挂名,是 ramfs 服务器对
 * "前缀匹配"的解析结果(直名未挂者回退路由到元名,解析在此)。
 * 柄编码=0x100|idx,与文件 ocb 1..N 区隔(READ 拒 EISDIR,
 * READDIR 以前缀过滤+basename 出+首现去重)。 */
#define RF_DIR_TAG  0x100u
#define RF_DIR_MAX  4u
struct rf_dir {
    u32 used;
    char prefix[RT_FD_DATA];
};
static struct rf_dir rf_dirs[RF_DIR_MAX];

/* b 是否 pre[0..dl) 前缀下的名字(b[dl]=='/' 或 NUL)。
 * 站67 根特判:dl==1(pre="/")时一切挂名形路径都在根下——旧判
 * b[dl]=='/' 对根恒不中("/bin/x" 的 b[1]='b'),根目录柄判死+
 * 根枚举零项,`ls /` 报 ENOENT(用户实测报障)。 */
static int rf_under(const char *b, const char *pre, u32 dl)
{
    u32 j;

    if (dl == 1u)
        return b[0] == '/';
    for (j = 0; j < dl; j++)
        if (b[j] != pre[j])
            return 0;
    return b[dl] == '/' || b[dl] == '\0';
}

/* pre 下是否还有活名(目录存在性) */
static int rf_prefix_any(const char *pre, u32 dl)
{
    u32 i;

    for (i = 0; i < rf_nnode; i++)
        if (rf_nodes[i].path[0] && rf_under(rf_nodes[i].path, pre, dl))
            return 1;
    return 0;
}

static void srv_ramfs(void *arg)
{
    struct rt_fdreq req;
    struct rt_recvinfo ri;
    int chid;
    long r;
    u32 i;

    (void)arg;
    chid = rt_msg_ch_create(0);
    if (chid <= 0)
        return;
    rf_parse();
    for (i = 0; i < rf_nnode; i++)
        rt_msg_name_attach(rf_nodes[i].path, chid);
    /* 站39:目录枚举元名(OPEN 之返 ocb=0=目录柄;READDIR 专用) */
    rt_msg_name_attach("/dev/ramfs", chid);
    for (;;) {
        if (rt_msg_recv(chid, &req, sizeof(req), RT_WAIT_FOREVER, &ri) != 0)
            continue;
        if (ri.rcvid == 0)
            continue;
        r = -22;
        switch (req.op) {
        case RT_FDOP_OPEN: {
            int idx = rf_find(req.data);

            if (idx >= 0) {
                r = (long)ocb_alloc((u32)idx);
                break;
            }
            if (req.data[0] == '/' && req.data[1] == 'd' &&
                req.data[2] == 'e' && req.data[3] == 'v' &&
                req.data[4] == '/' && req.data[5] == 'r' &&
                req.data[6] == 'a' && req.data[7] == 'm' &&
                req.data[8] == 'f' && req.data[9] == 's' &&
                !req.data[10]) {
                r = 0;                   /* 元名:全局枚举柄(站39) */
                break;
            }
            {   /* 站40:目录前缀柄——名空间归服务器,解析在此 */
                u32 dl = 0, k2;

                while (req.data[dl] && dl < RT_FD_DATA)
                    dl++;
                if (dl && rf_prefix_any(req.data, dl)) {
                    for (k2 = 0; k2 < RF_DIR_MAX; k2++)
                        if (!rf_dirs[k2].used) {
                            u32 m;

                            rf_dirs[k2].used = 1;
                            for (m = 0; m + 1 < RT_FD_DATA && req.data[m]; m++)
                                rf_dirs[k2].prefix[m] = req.data[m];
                            rf_dirs[k2].prefix[m] = '\0';
                            r = (long)(RF_DIR_TAG | (k2 + 1));
                            break;
                        }
                    if (k2 == RF_DIR_MAX)
                        r = -12;
                    break;
                }
            }
            r = -2;
            break;
        }
        case RT_FDOP_READ: {
            struct srv_ocb *o = req.ocb >= RF_DIR_TAG ? NULL :
                ocb_get((int)req.ocb);
            struct rf_node *nd;
            const char *src;
            u32 n;

            if (!o || o->node >= rf_nnode) {
                rt_msg_reply(chid, ri.rcvid, NULL, 0,
                             req.ocb >= RF_DIR_TAG ? -21 : -9);
                continue;                   /* 目录柄=EISDIR(站40) */
            }
            nd = &rf_nodes[o->node];
            n = req.a > RT_FD_RDATA ? RT_FD_RDATA : req.a;
            if (o->off >= nd->size)
                n = 0;                  /* EOF:status=0 面即此 */
            else if (n > nd->size - o->off)
                n = nd->size - o->off;
            src = nd->cow ? (const char *)(unsigned long)nd->cow + o->off
                          : rt_ramfs_start + nd->off + o->off;
            o->off += n;                /* 文件位置在 ocb 推进(resmgr 本义) */
            rt_msg_reply(chid, ri.rcvid, src, n, (long)n);
            continue;                   /* READ 走 rbuf 面:自答自续 */
        }
        case RT_FDOP_WRITE: {         /* 站39:写时复制到页池页(≤4KB) */
            struct srv_ocb *o = ocb_get((int)req.ocb);
            struct rf_node *nd;
            u32 n = req.a > RT_FD_DATA ? RT_FD_DATA : req.a;
            u32 i2;

            if (!o || o->node >= rf_nnode) {
                r = -9;
                break;
            }
            nd = &rf_nodes[o->node];
            if (o->off + n > 4096u) {
                r = -12;               /* 4KB/文件 v0 上限(一页) */
                break;
            }
            if (!nd->cow) {            /* 首写:内容拷入页池页 */
                u64 pg = rt_as_page_alloc();

                if (!pg) {
                    r = -12;
                    break;
                }
                nd->cow = (u32)pg;
                for (i2 = 0; i2 < nd->size && i2 < 4096u; i2++)
                    ((char *)(unsigned long)pg)[i2] =
                        rt_ramfs_start[nd->off + i2];
                for (; i2 < 4096u; i2++)
                    ((char *)(unsigned long)pg)[i2] = 0;
            }
            for (i2 = 0; i2 < n; i2++)
                ((char *)(unsigned long)nd->cow)[o->off + i2] =
                    req.data[i2];
            o->off += n;
            if (o->off > nd->size)
                nd->size = o->off;     /* 追加:长随位置长 */
            r = (long)n;
            break;
        }
        case RT_FDOP_CLOSE:
            if (!req.ocb)
                r = 0;                 /* 目录柄(0)关=无簿记 */
            else if (req.ocb >= RF_DIR_TAG) {
                u32 d = req.ocb & 0xFFu;

                if (d && d <= RF_DIR_MAX && rf_dirs[d - 1].used)
                    rf_dirs[d - 1].used = 0;
                r = 0;
            } else
                r = ocb_release((int)req.ocb);
            break;
        case RT_FDOP_POLL: {          /* 站43:可读=文件位置未到 EOF
                                      * (目录柄=枚举未尽=恒可读) */
            struct srv_ocb *o = ocb_get((int)req.ocb);
            struct rf_node *nd;

            if (!o || o->node >= rf_nnode) {
                r = req.ocb >= RF_DIR_TAG ? 1 : -9;
                break;
            }
            nd = &rf_nodes[o->node];
            r = o->off < nd->size ? 1 : 0;
            break;
        }
        case RT_FDOP_DUP:
            if (!req.ocb || req.ocb >= RF_DIR_TAG) {
                r = 0;                 /* 目录柄 DUP=零簿记(v0 记档) */
                break;
            }
            r = ocb_ref((int)req.ocb);
            break;
        case RT_FDOP_SEEK: {          /* 站39:rsv=whence(0SET/1CUR/2END) */
            struct srv_ocb *o = ocb_get((int)req.ocb);

            if (!o) {
                r = -9;
                break;
            }
            if (req.rsv == 1u)
                o->off += req.a;
            else if (req.rsv == 2u)
                o->off = rf_nodes[o->node].size + req.a;
            else
                o->off = req.a;        /* 站33 契约:默认 SET */
            if (o->off > rf_nodes[o->node].size)
                o->off = rf_nodes[o->node].size;   /* 越尾夹回(END 后读=EOF) */
            r = (long)o->off;
            break;
        }
        case RT_FDOP_CREATE: {        /* 站39:建即开(新空文件+挂名) */
            int idx = rf_find(req.data);

            if (idx >= 0) {
                r = -17;               /* -EEXIST */
                break;
            }
            if (rf_nnode >= RF_NODE_MAX) {
                r = -12;
                break;
            }
            idx = (int)rf_nnode++;
            {
                struct rf_node *nd = &rf_nodes[idx];
                u32 k;

                for (k = 0; k + 1 < RT_FD_DATA && req.data[k]; k++)
                    nd->path[k] = req.data[k];
                nd->path[k] = '\0';
                nd->off = 0;
                nd->size = 0;
                nd->cow = 0;
            }
            rt_msg_name_attach(rf_nodes[idx].path, chid);
            r = (long)ocb_alloc((u32)idx);
            break;
        }
        case RT_FDOP_UNLINK: {        /* 站39:死节点标记(免索引挪移
                                      * 撕开在册 ocb;页还池) */
            int idx = rf_find(req.data);

            if (idx < 0) {
                r = -2;
                break;
            }
            if (rf_nodes[idx].cow)
                rt_as_page_free(rf_nodes[idx].cow);
            rf_nodes[idx].cow = 0;
            rf_nodes[idx].path[0] = '\0';
            rf_nodes[idx].size = 0;
            rt_msg_name_detach(req.data);
            r = 0;
            break;
        }
        case RT_FDOP_READDIR: {       /* 站39 单答形(定谳:matched
                                      * continue 只续 for 环——连环
                                      * reply 终末覆写 status,恒收 0;
                                      * 单答形:一次走查恰好一次回执)。
                                      * 站40:回执=[d_type][名];两脸——
                                      * ocb=0 全局枚举(全路径,lsdemo 面),
                                      * ocb=目录前缀柄=basename 枚举
                                      * (首现去重 O(n²) 小表;名下有深径
                                      * =DT_DIR/busybox getdents64 面)。 */
            u32 cur = req.a, live = 0, k = 0;
            int answered = 0;

            if (req.ocb >= RF_DIR_TAG) {    /* 目录前缀柄脸 */
                u32 d = req.ocb & 0xFFu;
                struct rf_dir *dir = d && d <= RF_DIR_MAX &&
                    rf_dirs[d - 1].used ? &rf_dirs[d - 1] : NULL;
                u32 dl = 0;

                if (!dir) {
                    rt_msg_reply(chid, ri.rcvid, NULL, 0, -9);
                    continue;
                }
                while (dir->prefix[dl] && dl < RT_FD_DATA)
                    dl++;
                for (i = 0; i < rf_nnode && !answered; i++) {
                    const char *b = rf_nodes[i].path;
                    const char *c;
                    u32 cl = 0, first = 1, i2;

                    if (!b[0] || !rf_under(b, dir->prefix, dl) ||
                        (dl > 1u && b[dl] != '/'))
                        continue;   /* 站67:根(dl==1)的 b[1] 是名首
                                      * 字非 '/',深判豁免 */
                    c = b + (dl == 1u ? 1u : dl + 1u);
                                 /* 站67:根前缀 "/" 已含斜杠,名起点
                                  * =b+1;子目录前缀("/etc")的名起点
                                  * =b+dl+1(越过末斜杠)。旧统一 +1
                                  * 把根项名截首字(("/tc"=etc 丢 e,
                                  * 用户 ls / 报障定谳)。 */
                    while (c[cl] && c[cl] != '/')
                        cl++;
                    for (i2 = 0; i2 < i; i2++) {   /* 首现去重 */
                        const char *o = rf_nodes[i2].path;
                        const char *c2;
                        u32 ol = 0, m;

                        if (!o[0] || !rf_under(o, dir->prefix, dl) ||
                            (dl > 1u && o[dl] != '/'))
                            continue;   /* 站67:根深判豁免同过滤处 */
                        c2 = o + (dl == 1u ? 1u : dl + 1u);
                        while (c2[ol] && c2[ol] != '/')
                            ol++;
                        if (ol != cl)
                            continue;
                        for (m = 0; m < cl && c2[m] == c[m]; m++)
                            ;
                        if (m == cl) {
                            first = 0;
                            break;
                        }
                    }
                    if (!first)
                        continue;
                    if (live == cur) {
                        u8 dt = 8u;      /* DT_REG;有深径=DT_DIR */
                        u32 i3;

                        for (i3 = 0; i3 < rf_nnode; i3++) {
                            const char *o = rf_nodes[i3].path;

                            if (!o[0])
                                continue;
                            if (rf_under(o, b, dl + 1 + cl) &&
                                o[dl + 1 + cl] == '/') {
                                dt = 4u;
                                break;
                            }
                        }
                        req.data[0] = (char)dt;
                        for (k = 1; k - 1 < cl && k + 1 < RT_FD_RDATA; k++)
                            req.data[k] = c[k - 1];
                        req.data[k] = '\0';
                        k++;
                        answered = 1;
                    } else {
                        live++;
                    }
                }
            } else {                    /* 全局脸(站39 lsdemo 契约) */
                for (i = 0; i < rf_nnode && !answered; i++) {
                    if (!rf_nodes[i].path[0])
                        continue;
                    if (live == cur) {
                        req.data[0] = (char)8u;   /* DT_REG(全路径面) */
                        for (k = 1; k + 1 < RT_FD_RDATA &&
                                    rf_nodes[i].path[k - 1]; k++)
                            req.data[k] = rf_nodes[i].path[k - 1];
                        req.data[k] = '\0';
                        k++;
                        answered = 1;
                    } else {
                        live++;
                    }
                }
            }
            if (answered)
                rt_msg_reply(chid, ri.rcvid, req.data, k, (long)(live + 1));
            else
                rt_msg_reply(chid, ri.rcvid, NULL, 0, 0);
            continue;                  /* 已答自续:不落公共回执 */
        }
        case RT_FDOP_STAT: {          /* 站40:mode<<32|size(newfstatat) */
            int idx = rf_find(req.data);

            if (idx >= 0) {
                r = ((long)0x81A4u << 32) | rf_nodes[idx].size;
                break;                   /* S_IFREG|0644 */
            }
            {
                u32 dl = 0;

                while (req.data[dl] && dl < RT_FD_DATA)
                    dl++;
                if (dl && rf_prefix_any(req.data, dl))
                    r = (long)0x41EDu << 32;   /* S_IFDIR|0755 */
                else
                    r = -2;
            }
            break;
        }
        default:
            r = -22;
        }
        rt_msg_reply(chid, ri.rcvid, NULL, 0, r);
    }
}

/* ---- PM(一次性):stdio 0/1/2 绑 /dev/tty 后退场 ----
 * PM 启动固定序列的当前约束:动态服务协商位留待后续扩展,
 * 本站先落定 stdio 契约面。 */

static int fd_open_request(struct rt_proc *p, const char *path, u32 op,
                           bool console);

static void srv_pm(void *arg)
{
    rt_task_t *shell = arg;
    struct rt_proc *p = shell ? shell->proc : NULL;
    int i;

    if (!p)
        rt_panic("pm: missing shell process", 0);
    for (i = 0; i < 3; i++) {           /* stdio 0/1/2 三元组 */
        int tries = 0;
        int fd = -2;

        while (tries++ < 20) {
            fd = fd_open_request(p, "/dev/tty", RT_FDOP_OPEN, true);
            if (fd >= 0)
                break;
            rt_sleep_ticks(1);         /* 挂名未就:下一拍再试 */
        }
        if (fd != i)
            rt_panic("pm: stdio bind failed", (u32)i);
    }
    rt_puts_u64("srv: pm bound stdio, ramfs files=", (u64)rf_nnode, "\n");
    rt_ready_push(shell);
}

/* ---- fd 层(内核语境客户端;调用者=EL0 syscall 包装或 PM) ---- */

/* The FD table owns one reference for each occupied slot. A task pin
 * protects its snapshot before and after IPC. An admitted IPC request
 * owns an additional reference until reply or confirmed queue removal. */
static unsigned long open_files_lock;
static struct rt_open_file open_files[RT_OPEN_FILE_MAX];

static bool fd_valid(int fd)
{
    return fd >= 0 && (u32)fd < RT_FD_MAX;
}

static struct rt_fd *fd_lookup(struct rt_proc *p, int fd)
{
    if (!fd_valid(fd) || !p->fds[fd].file || p->fds[fd].reserved)
        return NULL;
    return &p->fds[fd];
}

static void fd_pin(struct rt_open_file *file)
{
    u32 i;

    for (i = 0; i < 2; i++) {
        if (!rt_cur->fd_pins[i]) {
            rt_cur->fd_pins[i] = file;
            return;
        }
    }
    rt_panic("FD pin overflow", i);
}

void rt_open_file_get(struct rt_open_file *file)
{
    u64 d;

    if (!file)
        return;
    d = rt_spin_lock(&open_files_lock);
    file->refs++;
    rt_spin_unlock(&open_files_lock, d);
}

void rt_open_file_closed(struct rt_open_file *file, long status)
{
    u64 d;

    if (status < 0) {
        /* The server may still own this OCB. Keep its connection and
         * report the failure once; a second CLOSE could hit a new OCB. */
        rt_puts_u64("fd: final close failed, coid=", (u64)file->coid, "");
        rt_puts_u64(" ocb=", file->ocb, "");
        rt_puts_u64(" status=", (u64)status, "\n");
        return;
    }
    if (file->coid > 0)
        rt_msg_conn_detach(file->coid);
    d = rt_spin_lock(&open_files_lock);
    file->allocated = false;
    rt_spin_unlock(&open_files_lock, d);
}

/* IRQs stay masked until the final reference is freed or transferred
 * to its reserved CLOSE message, including when the caller will wait. */
static long open_file_put(struct rt_open_file *file, bool wait, u64 daif)
{
    if (file) {
        u64 d = rt_spin_lock(&open_files_lock);
        bool last = --file->refs == 0;

        rt_spin_unlock(&open_files_lock, d);
        if (last) {
            if (file->opened)
                return rt_msg_close_fd(file, (u32)(file - open_files), wait, daif);
            rt_open_file_closed(file, 0);
        }
    }
    rt_daif_load(daif);
    return 0;
}

void rt_open_file_put(struct rt_open_file *file)
{
    if (file)
        open_file_put(file, false, rt_daif_save());
}

void rt_fd_put(struct rt_open_file *file)
{
    u64 d = rt_daif_save();
    u32 i;

    for (i = 0; i < 2; i++) {
        if (rt_cur->fd_pins[i] == file) {
            rt_cur->fd_pins[i] = NULL;
            open_file_put(file, false, d);
            return;
        }
    }
    rt_panic("missing FD pin", i);
}

void rt_fd_abandon_task(rt_task_t *task)
{
    u32 i;

    for (i = 0; i < 2; i++) {
        struct rt_open_file *file = task->fd_pins[i];

        task->fd_pins[i] = NULL;
        rt_open_file_put(file);
    }
}

static struct rt_open_file *fd_get(struct rt_proc *p, int fd,
                                   struct rt_fd *snapshot, bool *console)
{
    struct rt_open_file *file = NULL;
    struct rt_fd *slot;
    u64 d;

    if (console)
        *console = false;
    if (!p || !fd_valid(fd))
        return NULL;
    d = rt_spin_lock(&p->fd_lock);
    slot = fd_lookup(p, fd);
    if (slot) {
        if (snapshot)
            *snapshot = *slot;
        file = slot->file;
        rt_open_file_get(file);
        fd_pin(file);
    }
    if (console && fd < 3)
        *console = file ? file->console : p->fds[fd].generation == 0;
    rt_spin_unlock(&p->fd_lock, d);
    return file;
}

struct rt_open_file *rt_fd_get(struct rt_proc *p, int fd, struct rt_fd *snapshot)
{
    return fd_get(p, fd, snapshot, NULL);
}

struct rt_open_file *rt_fd_get_stdio(struct rt_proc *p, int fd, bool *console)
{
    return fd_get(p, fd, NULL, console);
}

static int fd_reserve(struct rt_proc *p, u32 count, int fd[],
                      struct rt_open_file *files[])
{
    u64 d, pool_daif;
    u32 i, free = 0;
    int status = -24;             /* EMFILE */

    if (!p)
        return -22;
    d = rt_spin_lock(&p->fd_lock);
    for (i = 0; i < RT_FD_MAX; i++) {
        if (!p->fds[i].file) {
            if (free < count)
                fd[free] = (int)i;
            free++;
        }
    }
    if (free < count || RT_FD_MAX - free + count > p->max_fd)
        goto out;

    status = -12;                 /* ENOMEM */
    free = 0;
    pool_daif = rt_spin_lock(&open_files_lock);
    for (i = 0; i < RT_OPEN_FILE_MAX && free < count; i++)
        if (!open_files[i].allocated)
            files[free++] = &open_files[i];
    if (free == count) {
        for (i = 0; i < count; i++) {
            struct rt_fd *slot = &p->fds[fd[i]];

            *files[i] = (struct rt_open_file){ .refs = 2, .allocated = true };
            slot->file = files[i];
            slot->reserved = true;
            slot->dircur = 0;
            slot->cloexec = 0;
            fd_pin(files[i]);
        }
        status = 0;
    }
    rt_spin_unlock(&open_files_lock, pool_daif);
out:
    rt_spin_unlock(&p->fd_lock, d);
    return status;
}

int rt_fd_reserve(struct rt_proc *p, struct rt_open_file **file)
{
    int fd, status = fd_reserve(p, 1, &fd, file);

    return status < 0 ? status : fd;
}

int rt_fd_reserve_pair(struct rt_proc *p, int fd[2], struct rt_open_file *files[2])
{
    return fd_reserve(p, 2, fd, files);
}

static void fd_publish(struct rt_proc *p, u32 count, const int fd[],
                       struct rt_open_file *const files[])
{
    u64 d = rt_spin_lock(&p->fd_lock);
    u32 i;

    for (i = 0; i < count; i++) {
        p->fds[fd[i]].generation++;
        p->fds[fd[i]].reserved = false;
    }
    rt_spin_unlock(&p->fd_lock, d);
    for (i = 0; i < count; i++)
        rt_fd_put(files[i]);
}

void rt_fd_publish(struct rt_proc *p, int fd, struct rt_open_file *file)
{
    fd_publish(p, 1, &fd, &file);
}

void rt_fd_publish_pair(struct rt_proc *p, const int fd[2],
                        struct rt_open_file *const files[2])
{
    fd_publish(p, 2, fd, files);
}

void rt_fd_cancel(struct rt_proc *p, int fd, struct rt_open_file *file)
{
    u64 d = rt_spin_lock(&p->fd_lock);

    p->fds[fd].file = NULL;
    rt_spin_unlock(&p->fd_lock, rt_daif_save());
    rt_open_file_put(file);       /* slot reference */
    rt_fd_put(file);              /* task reference */
    rt_daif_load(d);
}

static void fd_drop_selected(struct rt_proc *p, bool cloexec)
{
    struct rt_open_file *files[RT_FD_MAX];
    u64 d = rt_spin_lock(&p->fd_lock);
    u32 i, count = 0;

    for (i = 0; i < RT_FD_MAX; i++) {
        struct rt_fd *slot = &p->fds[i];

        if (slot->file && (!cloexec || (!slot->reserved && slot->cloexec))) {
            files[count++] = slot->file;
            slot->file = NULL;
        }
    }
    rt_spin_unlock(&p->fd_lock, rt_daif_save());
    for (i = 0; i < count; i++)
        rt_open_file_put(files[i]);
    rt_daif_load(d);
}

void rt_fd_close_all(struct rt_proc *p)
{
    fd_drop_selected(p, false);
}

void rt_fd_close_exec(struct rt_proc *p)
{
    fd_drop_selected(p, true);
}

long rt_fd_cloexec(struct rt_proc *p, int fd, long op, u64 flags)
{
    struct rt_fd *slot;
    long ret = -9;
    u64 d;

    if (!p)
        return ret;
    d = rt_spin_lock(&p->fd_lock);
    slot = fd_lookup(p, fd);
    if (slot) {
        if (op == 2)
            slot->cloexec = flags & FD_CLOEXEC;
        ret = op == 1 ? (long)slot->cloexec : 0;
    }
    rt_spin_unlock(&p->fd_lock, d);
    return ret;
}

void rt_fd_lower_limit(struct rt_proc *p, u32 limit)
{
    u64 d = rt_spin_lock(&p->fd_lock);

    if (limit && limit < p->max_fd)
        p->max_fd = limit;
    rt_spin_unlock(&p->fd_lock, d);
}

/* ---- 站41:CAPR fail-closed 执法点(fd 六门) ----
 * 无 CAP_VFS 即拒(-EPERM);零能力 create 起步的进程连名字
 * 都摸不到。fail-closed=缺省拒绝,授权是显式且唯一的。 */
static int vfs_check(struct rt_proc *p)
{
    return p && (p->caps & CAP_VFS);
}

static int fd_open_request(struct rt_proc *p, const char *path, u32 op,
                           bool console)
{
    struct rt_open_file *file;
    struct rt_fdreq req;
    int fd, status;
    u32 i;
    u64 d;

    if (!p)
        return -22;
    if (!vfs_check(p))
        return -1;
    fd = rt_fd_reserve(p, &file);
    if (fd < 0)
        return fd;
    file->console = console;

    d = rt_daif_save();
    status = op == RT_FDOP_OPEN ? rt_msg_name_prefix_open(path) : -2;
    if (status < 0)
        status = rt_msg_name_open("/dev/ramfs");
    if (status > 0)
        file->coid = status;
    rt_daif_load(d);

    if (status > 0) {
        fd_zero(&req, sizeof(req));
        req.op = op;
        for (i = 0; i + 1 < RT_FD_DATA && path[i]; i++)
            req.data[i] = path[i];
        status = (int)rt_msg_send_fd(NULL, file, &req, NULL, 0, SRV_TICKS);
    }
    if (status < 0) {
        rt_fd_cancel(p, fd, file);
        return status;
    }
    rt_fd_publish(p, fd, file);
    return fd;
}

int rt_fd_open(struct rt_proc *p, const char *kpath)
{
    return fd_open_request(p, kpath, RT_FDOP_OPEN, false);
}

long rt_fd_read_file(struct rt_open_file *file, char *kbuf, u32 len)
{
    struct rt_fdreq req;
    long status;

    fd_zero(&req, sizeof(req));
    req.op = RT_FDOP_READ;
    req.ocb = file->ocb;
    if (len > RT_FD_RDATA)
        len = RT_FD_RDATA;
    req.a = len;
    status = rt_msg_send_fd(file, NULL, &req, kbuf, len, SRV_TICKS);
    return status > (long)len ? (long)len : status;
}

long rt_fd_read(struct rt_proc *p, int fd, char *kbuf, u32 len)
{
    struct rt_open_file *file = rt_fd_get(p, fd, NULL);
    long status;

    if (!file)
        return -9;
    status = rt_fd_read_file(file, kbuf, len);
    rt_fd_put(file);
    return status;
}

long rt_fd_write_file(struct rt_open_file *file, const char *kbuf, u32 len)
{
    struct rt_fdreq req;
    long status;
    u32 i;

    fd_zero(&req, sizeof(req));
    req.op = RT_FDOP_WRITE;
    req.ocb = file->ocb;
    if (len > RT_FD_DATA)
        len = RT_FD_DATA;
    req.a = len;
    for (i = 0; i < len; i++)
        req.data[i] = kbuf[i];
    status = rt_msg_send_fd(file, NULL, &req, NULL, 0, SRV_TICKS);
    return status > (long)len ? (long)len : status;
}

long rt_fd_write(struct rt_proc *p, int fd, const char *kbuf, u32 len)
{
    struct rt_open_file *file = rt_fd_get(p, fd, NULL);
    long status;

    if (!file)
        return -9;
    status = rt_fd_write_file(file, kbuf, len);
    rt_fd_put(file);
    return status;
}

static long fd_seek_impl(struct rt_proc *p, int fd, u64 off, u32 whence)
{
    struct rt_open_file *file = rt_fd_get(p, fd, NULL);
    struct rt_fdreq req;
    long status;

    if (!file)
        return -9;
    fd_zero(&req, sizeof(req));
    req.op = RT_FDOP_SEEK;
    req.a = (u32)off;
    req.rsv = whence;
    req.ocb = file->ocb;
    status = rt_msg_send_fd(file, NULL, &req, NULL, 0, SRV_TICKS);
    rt_fd_put(file);
    return status;
}

long rt_fd_seek(struct rt_proc *p, int fd, u32 off)
{
    return fd_seek_impl(p, fd, off, 0u);      /* 站33 契约面:默认 SET */
}

int rt_fd_seek_whence(struct rt_proc *p, int fd, u64 off, u32 whence)
{
    return (int)fd_seek_impl(p, fd, off, whence);  /* 服务器返新位/负 errno */
}

/* 站39:建即开(create 与 open 同径:回执即 ocb,fd 登记同式) */
long rt_fd_create(struct rt_proc *p, const char *kpath)
{
    return fd_open_request(p, kpath, RT_FDOP_CREATE, false);
}

long rt_fd_unlink(struct rt_proc *p, const char *kpath)
{
    struct rt_fdreq req;
    int coid, r;
    u32 i;

    if (!p)
        return -22;
    if (!vfs_check(p))
        return -1;                     /* 站41:CAP_VFS fail-closed */
    coid = rt_msg_name_open(kpath);
    if (coid < 0)
        return coid;                   /* -ENOENT:无人挂此名 */
    fd_zero(&req, sizeof(req));
    req.op = RT_FDOP_UNLINK;
    for (i = 0; i + 1 < RT_FD_DATA && kpath[i]; i++)
        req.data[i] = kpath[i];
    req.data[i] = '\0';
    r = (int)rt_msg_send(coid, &req, sizeof(req), NULL, 0, CLOSE_TICKS);
    rt_msg_conn_detach(coid);          /* 摘名后此连接即弃 */
    return r;
}

/* 目录枚举:游标进,路径出,返下一游标(0=末) */
long rt_fd_dir(struct rt_proc *p, int index, char *kpath, u32 len)
{
    struct rt_fdreq req;
    struct rt_recvinfo ri;
    long r;
    int coid;

    if (!p || !kpath || !len)
        return -22;
    if (!vfs_check(p))
        return -1;                     /* 站41:CAP_VFS fail-closed */
    coid = rt_msg_name_open("/dev/ramfs");
    if (coid < 0)
        return coid;
    fd_zero(&req, sizeof(req));
    req.op = RT_FDOP_READDIR;
    req.a = (u32)index;
    r = rt_msg_send(coid, &req, sizeof(req), kpath, len, SRV_TICKS);
    rt_msg_conn_detach(coid);
    if (r <= 0)
        return r;                       /* 0=枚举终;负=errno */
    (void)ri;
    {   /* 站40:回执=[d_type][名]——剥型字节,名左移一 */
        u32 j;

        for (j = 1; j < len && kpath[j]; j++)
            kpath[j - 1] = kpath[j];
        kpath[j - 1] = '\0';
    }
    return r;                           /* 正=下一游标(status 面;名
                                          * 已落 kpath。每枚举一事一
                                          * 连接往返=v0 诚实成本记档) */
}

/* 站43:可读查询往返(POLL wire op 的客户端面;ppoll 每有效 fd
 * 一次串行往返——轮询面 v0,事件回调=后弧)。返 1 可读/0 无/负错。 */
long rt_fd_poll(struct rt_proc *p, int fd)
{
    struct rt_open_file *file = rt_fd_get(p, fd, NULL);
    struct rt_fdreq req;
    long status;

    if (!file)
        return -9;
    fd_zero(&req, sizeof(req));
    req.op = RT_FDOP_POLL;
    req.ocb = file->ocb;
    status = rt_msg_send_fd(file, NULL, &req, NULL, 0, SRV_TICKS);
    rt_fd_put(file);
    return status;
}

int rt_fd_close(struct rt_proc *p, int fd)
{
    struct rt_open_file *file;
    struct rt_fd *slot;
    u64 d;

    if (!p)
        return -9;
    d = rt_spin_lock(&p->fd_lock);
    slot = fd_lookup(p, fd);
    if (!slot) {
        rt_spin_unlock(&p->fd_lock, d);
        return -9;
    }
    file = slot->file;
    slot->file = NULL;
    rt_spin_unlock(&p->fd_lock, rt_daif_save());
    return (int)open_file_put(file, true, d);
}

void rt_fd_fork(struct rt_proc *pp, struct rt_proc *cp)
{
    u64 d = rt_spin_lock(&pp->fd_lock);
    u32 i;

    /* The child is still private. Share the open descriptions locally. */
    cp->max_fd = pp->max_fd;
    for (i = 0; i < RT_FD_MAX; i++) {
        if (pp->fds[i].reserved)
            continue;
        cp->fds[i] = pp->fds[i];
        rt_open_file_get(cp->fds[i].file);
    }
    rt_spin_unlock(&pp->fd_lock, d);
}

/* ---- 站40:busybox POSIX 薄面(fd 层三门) ---- */

/* getdents64:一次一名(POSIX 合法面,短读短答)。fd 私域 dircur
 * 持游标,回执 status 兑付下一游标(0=末)。dirent64 手搓布局
 * (aarch64:ino/off 各 8B+reclen 2B+type 1B+名)。 */
long rt_fd_getdents64(struct rt_proc *p, int fd, char *ubuf, u32 len)
{
    struct rt_fdreq req;
    char kname[RT_FD_RDATA];
    struct rt_fd snapshot;
    struct rt_open_file *file;
    u64 d;
    long r;
    u32 nl = 0, reclen, i;
    struct {
        u64 ino;
        long off;
        u16 reclen;
        u8 type;
        char name[RT_FD_RDATA];
    } de;

    file = rt_fd_get(p, fd, &snapshot);
    if (!file)
        return -9;
    if (!vfs_check(p)) {
        r = -1;
        goto out;
    }
    fd_zero(&req, sizeof(req));
    req.op = RT_FDOP_READDIR;
    req.ocb = file->ocb;
    req.a = snapshot.dircur;
    fd_zero(kname, sizeof(kname));
    r = rt_msg_send_fd(file, NULL, &req, kname, sizeof(kname),
                    SRV_TICKS);
    if (r <= 0)
        goto out;
    for (i = 1; i < sizeof(kname) && kname[i]; i++)
        nl++;                          /* 名长(NUL 不计) */
    reclen = (19u + nl + 1u + 7u) & ~7u;
    if (reclen > len) {
        r = -22;
        goto out;
    }
    for (i = 0; i < sizeof(de); i++)
        ((char *)&de)[i] = 0;      /* 零填:name 收 NUL、尾垫干净(busybox 消费面) */
    de.ino = snapshot.dircur + 1;
    de.off = r;
    de.reclen = (u16)reclen;
    de.type = (u8)kname[0];
    for (i = 0; i < nl; i++)
        de.name[i] = kname[1 + i];
    /* sys_getdents64 bounds-checks ubuf. Keep the cursor on copy failure. */
    if (rt_copy_to_user(ubuf, &de, reclen)) {
        r = -ES_EFAULT;
        goto out;
    }
    d = rt_spin_lock(&p->fd_lock);
    if (p->fds[fd].generation == snapshot.generation &&
        p->fds[fd].file == file && !p->fds[fd].reserved)
        p->fds[fd].dircur = (u32)r;
    rt_spin_unlock(&p->fd_lock, d);
    r = reclen;
out:
    rt_fd_put(file);
    return r;
}

/* newfstatat:mode<<32|size(status 面;busybox ls 分类面) */
long rt_fd_fstatat(struct rt_proc *p, const char *kpath, u32 *mode,
                   u32 *size)
{
    struct rt_fdreq req;
    int coid;
    long r;
    u32 i;

    if (!p || !kpath)
        return -22;
    if (!vfs_check(p))
        return -1;                     /* 站41:CAP_VFS fail-closed */
    coid = rt_msg_name_open(kpath);
    if (coid < 0) {
        coid = rt_msg_name_open("/dev/ramfs");   /* 目录回退(OPEN 同律) */
        if (coid < 0)
            return coid;
    }
    fd_zero(&req, sizeof(req));
    req.op = RT_FDOP_STAT;
    for (i = 0; i + 1 < RT_FD_DATA && kpath[i]; i++)
        req.data[i] = kpath[i];
    req.data[i] = '\0';
    r = rt_msg_send(coid, &req, sizeof(req), NULL, 0, SRV_TICKS);
    rt_msg_conn_detach(coid);
    if (r < 0)
        return r;
    if (mode)
        *mode = (u32)((u64)r >> 32);
    if (size)
        *size = (u32)r;
    return 0;
}

long rt_fd_dup3(struct rt_proc *p, int oldfd, int newfd)
{
    struct rt_open_file *replaced = NULL;
    struct rt_fd *old, *target;
    long status = -9;
    u64 d, generation;

    if (!p || !fd_valid(newfd))
        return status;
    d = rt_spin_lock(&p->fd_lock);
    old = fd_lookup(p, oldfd);
    target = &p->fds[newfd];
    if (!old)
        goto out;
    if (newfd == oldfd) {
        status = newfd;
        goto out;
    }
    if (target->file && target->reserved) {
        status = -16;             /* a concurrent open owns this number */
        goto out;
    }
    generation = target->generation + 1;
    replaced = target->file;
    rt_open_file_get(old->file);
    *target = *old;
    target->generation = generation;
    status = newfd;
out:
    rt_spin_unlock(&p->fd_lock, rt_daif_save());
    rt_open_file_put(replaced);
    rt_daif_load(d);
    return status;
}

/* ---- 站64:内核侧直写(崩溃取证面) ----
 * coredump=系统取证行为:crash 语境(死者本人,EL1 内核态,页表在役,
 * 紧跟 sys_exit)一次直写,零消息往返——消息面=活任务的活路,取证面=
 * 死者最短路径。用户服务的三段消息面不动(文件内容仍只经消息送达
 * 用户);不挂名(open 走站 40 元名回退路由,rf_find 按表查即中——
 * CREATE 的 name_attach 是服务器语境的活,取证语境不走)。
 * 单核调度=写者独占(CREATE 同序:字段先填,rf_nnode++ 殿后=半节点
 * 不可见);一页上限与站 39 COW 同律。 */
int rt_ramfs_core_store(const char *path, const void *buf, u32 len)
{
    struct rf_node *nd;
    u64 pg = 0;
    u32 i;
    int idx = rf_find(path);

    if (len > 4096u)
        return -12;                    /* 一页/文件(站39 COW 同律) */
    if (idx < 0) {
        if (rf_nnode >= RF_NODE_MAX)
            return -12;
        idx = (int)rf_nnode++;
        nd = &rf_nodes[idx];
        for (i = 0; path[i] && i + 1 < sizeof(nd->path); i++)
            nd->path[i] = path[i];
        nd->path[i] = '\0';
        nd->off = 0;
        nd->size = 0;
        nd->cow = 0;
    }
    nd = &rf_nodes[idx];
    if (!nd->cow) {
        pg = rt_as_page_alloc();
        if (!pg)
            return -12;
        nd->cow = (u32)pg;
        for (i = 0; i < 4096u; i++)
            ((char *)(unsigned long)pg)[i] = 0;
    }
    for (i = 0; i < len; i++)
        ((char *)(unsigned long)nd->cow)[i] = ((const char *)buf)[i];
    nd->size = len;
    return 0;
}

/* ---- 开机链(固定序列;sys_exit 的 fd 关闭在 rt_syscall.c) ---- */

void rt_srv_boot(rt_task_t *shell)
{
    if (!rt_task_create("ttysrv", srv_tty, NULL, 8))
        rt_puts("srv: ttysrv spawn failed\n");
    if (!rt_task_create("ramfs", srv_ramfs, NULL, 8))
        rt_puts("srv: ramfs spawn failed\n");
    if (!rt_task_create("pm", srv_pm, shell, 8))
        rt_panic("boot: pm spawn failed", 0);
    rt_pipe_boot();                  /* 站37:pipesrv(stdio 绑定后起,
                                      * 与 tty/ramfs 无交互序) */
    rt_blk_srv_boot();               /* 站39:blksrv(IRQ 登记+第四服
                                      * 务器;探针相已在 boot 序前段) */
    rt_rng_boot();                   /* 站40:rngsrv(第五,/dev/random) */
    rt_procfs_boot();                /* 站40:procsrv(第六,/proc) */
    rt_slog_boot();                  /* 站40:slogsrv(第七,/dev/slog) */
    rt_ham_boot();                   /* 站52:hamsrv(健康扫描,静默) */
    rt_sock_boot();                  /* 站57:socksrv(第九,/dev/sock;
                                      * 静默零 boot 期往返——站 50 纪律) */
}
