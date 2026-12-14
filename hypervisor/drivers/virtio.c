/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
/* virtio:virtio-mmio legacy + split virtqueue + virtio-blk(第十站) */
#include "drivers/include/virtio.h"
#include "kernel/include/util.h"
#include "kernel/include/vm.h"

#define PAGE 4096UL

/* virtqueue split 布局(legacy 公式,宿主与 guest 驱动两侧自洽):
 *   desc 表:基址(QueuePFN<<12)起 16N 字节
 *   avail 环:紧随 desc(2 对齐):u16 flags/idx + N x u16 ring + u16 used_event
 *   used 环:avail 后 4096 对齐:u16 flags/idx + N x {u32 id,u32 len} + u16 avail_event */
struct vq_desc {
    u64 addr;
    u32 len;
    u16 flags;
    u16 next;
};

static u64 desc_off(void)     { return 0UL; }
static u64 avail_off(u32 num) { return 16UL * num; }
static u64 used_off(u32 num)
{
    return (avail_off(num) + 6UL + 2UL * num + (PAGE - 1)) & ~(PAGE - 1);
}

/* 静态磁盘(承接第九站 vblk 的数组,迁移即结构连续:自制协议退役,
 * 行业标准接管,数据一个字节不动)。不经 vm_create 复位——销毁
 * 重建数据保留是结构保证。 */
static u8 virtio_disk[ESHINE_MAX_VMS][VIRTIO_SECTORS * 512UL];

/* Split used ring. The mapped size is derived from the owning queue. */
struct vq_used {
    u16 flags;
    u16 idx;
    struct { u32 id; u32 len; } e[];
};

/* 三描述符链服务:header(type/sector) + data(512B) + status(1B)。
 * 参数越界:status=ERR 照常完成(设备级默认拒绝,不杀 guest)。
 * 畸形链(断链/翻译失败):跳过该请求——单 CPU 同步服务,无竞态。 */
static void virtio_process_avail(struct eshine_vm *vm, u32 vmid)
{
    struct virtio_mmio *vt = &vm->virtio;
    u32 n = vt->queue_num;
    u64 base = (u64)vt->queue_pfn << 12;
    struct vq_desc *desc;
    u16 *avail;
    struct vq_used *used;
    u16 avail_idx;

    if (n == 0u || vt->queue_pfn == 0u)
        return;
    desc = (struct vq_desc *)vm_ipa_to_pa(vm, base + desc_off(), 16UL * n);
    avail = (u16 *)vm_ipa_to_pa(vm, base + avail_off(n), 6UL + 2UL * n);
    used = (struct vq_used *)vm_ipa_to_pa(vm, base + used_off(n),
                                          6UL + 8UL * n);
    if (desc == NULL || avail == NULL || used == NULL)
        return;

    avail_idx = avail[1];                    /* avail->idx */

    /* 门铃语义:把宿主消费点推进到 avail->idx(批量清) */
    while (vt->last_avail != avail_idx) {
        u16 head = avail[2 + (vt->last_avail & (n - 1))];
        struct vq_desc *d;
        u8 *hdr, *data, *stat;
        u32 type, sector, len;
        bool err = false;

        /* ①header 16B(type/rsvd/sector) */
        d = &desc[head];
        if (!(d->flags & VIRTQ_DESC_F_NEXT))
            goto skip;
        hdr = (u8 *)vm_ipa_to_pa(vm, d->addr, 16UL);
        if (hdr == NULL)
            goto skip;
        type = *(u32 *)(void *)hdr;
        sector = *(u32 *)(void *)(hdr + 8);

        /* ②data */
        d = &desc[d->next];
        if (!(d->flags & VIRTQ_DESC_F_NEXT))
            goto skip;
        data = (u8 *)vm_ipa_to_pa(vm, d->addr, d->len);
        if (data == NULL || d->len == 0UL)
            goto skip;
        len = d->len;

        /* ③status 1B */
        d = &desc[d->next];
        stat = (u8 *)vm_ipa_to_pa(vm, d->addr, 1UL);
        if (stat == NULL)
            goto skip;

        /* 扇区 I/O:同一静态磁盘(vblk 时代的数组) */
        if (sector >= VIRTIO_SECTORS || type > 1u) {
            err = true;
        } else {
            u8 *sec = virtio_disk[vmid] + (u64)sector * 512UL;
            u32 m = len < 512u ? len : 512u;

            if (type == 0u)                  /* IN:设备->guest(读) */
                memcpy(data, sec, m);
            else                            /* OUT:guest->设备(写) */
                memcpy(sec, data, m);
        }
        *stat = err ? 1u : 0u;

        /* used 环 append */
        used->e[used->idx & (n - 1)].id = head;
        used->e[used->idx & (n - 1)].len = 512UL;
        used->idx++;
skip:
        vt->last_avail++;
    }
    vt->int_pend = 1u;                       /* used 环更新:完成挂起 */
}

void virtio_mmio_write(struct eshine_vm *vm, u32 vmid, u64 off, u64 val)
{
    struct virtio_mmio *vt = &vm->virtio;

    switch (off) {
    case VIRTIO_REG_DRV_FEATURES:
        vt->drv_features = (u32)val;        /* 本站零特性:接受即记账 */
        return;
    case VIRTIO_REG_DRV_FEAT_SEL:
        return;                             /* 仅 0 字有效,不记账 */
    case VIRTIO_REG_QUEUE_SEL:
        vt->queue_sel = (u32)val;           /* 单队列:非 0 视无效 */
        return;
    case VIRTIO_REG_QUEUE_NUM:
        if (((u32)val & ((u32)val - 1u)) == 0u && (u32)val <= VIRTIO_QUEUE_MAX)
            vt->queue_num = (u32)val;
        else
            vt->status |= VIRTIO_STATUS_FAILED;
        return;
    case VIRTIO_REG_QUEUE_ALIGN:           /* legacy:布局公式按 4096 固化,
                                             * 他值即 FAILED(诚实拒绝) */
        if ((u32)val == 4096u)
            vt->queue_align = (u32)val;
        else
            vt->status |= VIRTIO_STATUS_FAILED;
        return;
    case VIRTIO_REG_QUEUE_PFN:
        vt->queue_pfn = (u32)val;
        vt->last_avail = 0;                 /* 新队列:消费点归零 */
        return;
    case VIRTIO_REG_QUEUE_NOTIFY:
        if ((u32)val == 0u)
            virtio_process_avail(vm, vmid);
        return;
    case VIRTIO_REG_INT_ACK:
        vt->int_pend &= ~((u32)val & 1u);
        return;
    case VIRTIO_REG_STATUS:
        vt->status = (u32)val & 0xFFu;      /* guest 写全量:含复位 */
        return;
    default:
        return;                             /* 只读寄存器写忽略 */
    }
}

u64 virtio_mmio_read(struct eshine_vm *vm, u32 vmid, u64 off)
{
    struct virtio_mmio *vt = &vm->virtio;

    (void)vmid;
    switch (off) {
    case VIRTIO_REG_MAGIC:
        return 0x74726976UL;                /* 'v','i','r','t' */
    case VIRTIO_REG_VERSION:
        return 1UL;                         /* legacy 接口(v1 真身) */
    case VIRTIO_REG_DEVICE_ID:
        return 2UL;                         /* block */
    case VIRTIO_REG_VENDOR_ID:
        return 0x4553UL;                    /* 'ES' */
    case VIRTIO_REG_DEV_FEATURES:
        return 0UL;                         /* 零特性位(读写已含) */
    case VIRTIO_REG_DEV_FEAT_SEL:
        return 0UL;
    case VIRTIO_REG_QUEUE_SEL:
        return vt->queue_sel;
    case VIRTIO_REG_QUEUE_NUM_MAX:
        return VIRTIO_QUEUE_MAX;
    case VIRTIO_REG_QUEUE_PFN:
        return vt->queue_pfn;
    case VIRTIO_REG_INT_STATUS:
        return vt->int_pend & 1UL;
    case VIRTIO_REG_STATUS:
        return vt->status;
    case VIRTIO_REG_QUEUE_ALIGN:
        return vt->queue_align;
    default:
        if (off >= VIRTIO_REG_CONFIG && off < VIRTIO_REG_CONFIG + 8) {
            /* virtio-blk 配置区:capacity(u64 LE,扇区数)。
             * 越界读移出,防 shift>=64 UB */
            u64 cap = VIRTIO_SECTORS;
            return cap >> ((off - VIRTIO_REG_CONFIG) * 8);
        }
        return 0UL;
    }
}

bool virtio_irq_ready(const struct eshine_vm *vm)
{
    /* DRIVER_OK 兼任中断使能(virtio-mmio 无 IMSC) */
    return (vm->virtio.status & VIRTIO_STATUS_DRIVER_OK) != 0u &&
           (vm->virtio.int_pend & 1u) != 0u;
}

/* Host opt-in selects the VM0–VM2 Ethernet link before either VM boots.
 * Default VM2 operation retains the standalone profile. */
#define VIRTIO_MAX_FRAME 1526u
#define VNET_DESC_WRITE  2u
#define VNET_DESC_FLAGS  (VIRTQ_DESC_F_NEXT | VNET_DESC_WRITE)

static const u8 rt_mac[6] = {0x52, 0x55, 0x0a, 0x00, 0x01, 0x58};
static const u8 linux_mac[6] = {0x52, 0x55, 0x0a, 0x00, 0x02, 0x58};
static u8 vnet_frame[VIRTIO_MAX_FRAME];
static unsigned long vnet_lock_word;
static bool vnet_link_enabled;

static u64 vnet_lock(void)
{
    u64 daif;

    __asm__ volatile("mrs %0, daif" : "=r"(daif));
    __asm__ volatile("msr daifset, #0xf" ::: "memory");
    for (;;) {
        unsigned long value;
        unsigned int busy;

        __asm__ volatile("ldaxr %0, [%1]" : "=r"(value)
                         : "r"(&vnet_lock_word) : "memory");
        if (!value) {
            __asm__ volatile("stxr %w0, %1, [%2]" : "=&r"(busy)
                             : "r"(1UL), "r"(&vnet_lock_word) : "memory");
            if (!busy)
                return daif;
        }
        __asm__ volatile("yield");
    }
}

static void vnet_unlock(u64 daif)
{
    __asm__ volatile("stlr %0, [%1]" :: "r"(0UL), "r"(&vnet_lock_word)
                     : "memory");
    __asm__ volatile("msr daif, %0" :: "r"(daif) : "memory");
}

void virtio_net_set_link(bool enabled)
{
    u64 daif = vnet_lock();

    vnet_link_enabled = enabled;
    vnet_unlock(daif);
}

static u32 vnet_queue_max(void)
{
    return vnet_link_enabled ? VIRTIO_NET_QUEUE_MAX : VIRTIO_QUEUE_MAX;
}

void virtio_net_attach(struct eshine_vm *vm)
{
    u64 daif = vnet_lock();

    vm->vnet.attached = true;
    vnet_unlock(daif);
}

void virtio_net_reset(struct eshine_vm *vm)
{
    u64 daif = vnet_lock();

    memset(&vm->vnet, 0, sizeof(vm->vnet));
    vnet_unlock(daif);
}

struct vnet_queue {
    volatile struct vq_desc *desc;
    volatile u16 *avail;
    volatile struct vq_used *used;
    u32 size;
};

/* Only the device owner's private RAM is a valid DMA target. */
static void *vnet_dma(const struct eshine_vm *vm, u64 ipa, u64 bytes)
{
    const struct mem_region *ram = &vm->mem[0];

    if (ipa < ram->ipa || bytes > ram->size ||
        ipa - ram->ipa > ram->size - bytes)
        return NULL;
    return (void *)(ram->pa + ipa - ram->ipa);
}

static bool vnet_queue(const struct eshine_vm *vm, u32 id,
                       struct vnet_queue *queue)
{
    const struct virtio_net *vn = &vm->vnet;
    u64 base = (u64)vn->queue_pfn[id] << 12;
    u32 n = vn->queue_num[id];

    if (!base || !n || n > vnet_queue_max() || (n & (n - 1u)))
        return false;
    queue->size = n;
    queue->desc = vnet_dma(vm, base, 16UL * n);
    queue->avail = vnet_dma(vm, base + avail_off(n), 6UL + 2UL * n);
    queue->used = vnet_dma(vm, base + used_off(n), 6UL + 8UL * n);
    return queue->desc && queue->avail && queue->used;
}

static void vnet_complete(struct virtio_net *vn, const struct vnet_queue *q,
                          u32 queue, u16 head, u32 len)
{
    u16 index = q->used->idx;
    u32 slot = index & (q->size - 1u);

    q->used->e[slot].id = head;
    q->used->e[slot].len = len;
    __asm__ volatile("dmb ishst" ::: "memory");
    q->used->idx = (u16)(index + 1u);
    vn->last_avail[queue]++;
    vn->int_pend = 1u;
}

static bool vnet_live(const struct eshine_vm *vm)
{
    return vm->vnet.attached &&
           (vm->vnet.status & (VIRTIO_STATUS_DRIVER_OK | VIRTIO_STATUS_FAILED))
           == VIRTIO_STATUS_DRIVER_OK;
}

static void vnet_deliver(struct eshine_vm *vm, u32 len)
{
    struct virtio_net *vn = &vm->vnet;
    struct vnet_queue rx;
    struct vq_desc desc;
    u16 last = vn->last_avail[VIRTIO_NET_RX];
    u16 pending, head;
    u8 *buf;

    if (!vnet_live(vm) || !vnet_queue(vm, VIRTIO_NET_RX, &rx))
        return;
    pending = (u16)(rx.avail[1] - last);
    if (!pending || pending > rx.size)
        return;
    __asm__ volatile("dmb ishld" ::: "memory");
    head = rx.avail[2 + (last & (rx.size - 1u))];
    if (head >= rx.size)
        return;
    desc = rx.desc[head];
    if (desc.flags != VNET_DESC_WRITE || desc.len < VIRTIO_NET_HDR + len)
        return;
    buf = vnet_dma(vm, desc.addr, VIRTIO_NET_HDR + len);
    if (!buf)
        return;
    memset(buf, 0, VIRTIO_NET_HDR);
    memcpy(buf + VIRTIO_NET_HDR, vnet_frame, len);
    vnet_complete(vn, &rx, VIRTIO_NET_RX, head, VIRTIO_NET_HDR + len);
}

static u32 vnet_read_frame(const struct eshine_vm *vm,
                           const struct vnet_queue *tx, u16 head)
{
    u32 skip = VIRTIO_NET_HDR;
    u32 len = 0;

    for (u32 i = 0; i < tx->size; ++i) {
        struct vq_desc desc;
        const u8 *buf;
        u32 start;

        if (head >= tx->size)
            return 0;
        desc = tx->desc[head];
        if (desc.flags & ~VIRTQ_DESC_F_NEXT ||
            desc.len > VIRTIO_MAX_FRAME + VIRTIO_NET_HDR)
            return 0;
        if (desc.len) {
            buf = vnet_dma(vm, desc.addr, desc.len);
            if (!buf)
                return 0;
            start = desc.len < skip ? desc.len : skip;
            skip -= start;
            if (desc.len - start > VIRTIO_MAX_FRAME - len)
                return 0;
            memcpy(vnet_frame + len, buf + start, desc.len - start);
            len += desc.len - start;
        }
        if (!(desc.flags & VIRTQ_DESC_F_NEXT))
            return len >= 14u ? len : 0;
        head = desc.next;
    }
    return 0;
}

static bool vnet_link_frame(u32 vmid)
{
    const u8 *src = vmid == 0 ? rt_mac : linux_mac;
    const u8 *dst = vmid == 0 ? linux_mac : rt_mac;
    bool unicast = true;
    bool broadcast = true;

    for (u32 i = 0; i < 6; ++i) {
        if (vnet_frame[6 + i] != src[i])
            return false;
        unicast &= vnet_frame[i] == dst[i];
        broadcast &= vnet_frame[i] == 0xffu;
    }
    return unicast || broadcast;
}

static void virtio_net_process_tx(struct eshine_vm *vm)
{
    struct virtio_net *vn = &vm->vnet;
    struct eshine_vm *peer = vm_of_vcpu(vm_vcpu(vm->vmid == 0 ? 2 : 0));
    struct vnet_queue tx;
    u16 last, pending;

    if (!vnet_live(vm) || !vnet_queue(vm, VIRTIO_NET_TX, &tx))
        return;
    last = vn->last_avail[VIRTIO_NET_TX];
    pending = (u16)(tx.avail[1] - last);
    if (pending > tx.size)
        return;
    __asm__ volatile("dmb ishld" ::: "memory");
    while (pending--) {
        u16 head = tx.avail[2 + (last++ & (tx.size - 1u))];
        u32 len = vnet_read_frame(vm, &tx, head);

        if (len && vnet_link_enabled) {
            if (vnet_live(peer) && vnet_link_frame(vm->vmid))
                vnet_deliver(peer, len);
        } else if (len && !(vnet_frame[12] == 8u && vnet_frame[13] == 6u)) {
            vnet_deliver(vm, len);
        }
        vnet_complete(vn, &tx, VIRTIO_NET_TX, head, 0);
    }
}

static void vnet_write(struct eshine_vm *vm, u64 off, u64 val)
{
    struct virtio_net *vn = &vm->vnet;


    switch (off) {
    case VIRTIO_REG_DRV_FEATURES:
        vn->drv_features = (u32)val & (u32)VIRTIO_NET_F_MAC;  /* 只收 MAC 位 */
        return;
    case VIRTIO_REG_DRV_FEAT_SEL:
        return;
    case VIRTIO_REG_QUEUE_SEL:
        vn->queue_sel = (u32)val;           /* 0 rx/1 tx;他值选不中队 */
        return;
    case VIRTIO_REG_QUEUE_NUM:
        if (((u32)val & ((u32)val - 1u)) == 0u && (u32)val <= vnet_queue_max() &&
            vn->queue_sel < VIRTIO_NET_QUEUES)
            vn->queue_num[vn->queue_sel] = (u32)val;
        else
            vn->status |= VIRTIO_STATUS_FAILED;
        return;
    case VIRTIO_REG_QUEUE_ALIGN:
        if ((u32)val == 4096u)
            vn->queue_align = (u32)val;
        else
            vn->status |= VIRTIO_STATUS_FAILED;
        return;
    case VIRTIO_REG_QUEUE_PFN:
        if (vn->queue_sel < VIRTIO_NET_QUEUES) {
            vn->queue_pfn[vn->queue_sel] = (u32)val;
            vn->last_avail[vn->queue_sel] = 0;
        }
        return;
    case VIRTIO_REG_QUEUE_NOTIFY:
        if ((u32)val == VIRTIO_NET_TX)
            virtio_net_process_tx(vm);
        return;                             /* rx kick:v0 无待灌帧 */
    case VIRTIO_REG_INT_ACK:
        vn->int_pend &= ~((u32)val & 1u);
        return;
    case VIRTIO_REG_STATUS:
        if (val == 0) {
            memset(vn, 0, sizeof(*vn));
            vn->attached = true;   /* Guest reset leaves the port attached. */
        } else {
            vn->status = (u32)val & 0xffu;
        }
        return;
    default:
        return;
    }
}

static u64 vnet_read(struct eshine_vm *vm, u32 vmid, u64 off)
{
    const u8 *vnet_mac = vmid == 0 ? rt_mac : linux_mac;
    struct virtio_net *vn = &vm->vnet;

    switch (off) {
    case VIRTIO_REG_MAGIC:
        return 0x74726976UL;
    case VIRTIO_REG_VERSION:
        return 1UL;                         /* legacy(v1 真身,与 blk 同律) */
    case VIRTIO_REG_DEVICE_ID:
        return 1UL;                         /* net(OASIS §5.1.2) */
    case VIRTIO_REG_VENDOR_ID:
        return 0x4553UL;                    /* 'ES' */
    case VIRTIO_REG_DEV_FEATURES:
        return VIRTIO_NET_F_MAC;            /* 唯一特性:配置区 MAC */
    case VIRTIO_REG_DEV_FEAT_SEL:
        return 0UL;
    case VIRTIO_REG_QUEUE_SEL:
        return vn->queue_sel;
    case VIRTIO_REG_QUEUE_NUM_MAX:
        return vnet_queue_max();
    case VIRTIO_REG_QUEUE_PFN:
        return vn->queue_sel < VIRTIO_NET_QUEUES
                   ? vn->queue_pfn[vn->queue_sel] : 0UL;
    case VIRTIO_REG_INT_STATUS:
        return vn->int_pend & 1UL;
    case VIRTIO_REG_STATUS:
        return vn->status;
    case VIRTIO_REG_QUEUE_ALIGN:
        return vn->queue_align;
    default:
        if (off >= VIRTIO_REG_CONFIG && off < VIRTIO_REG_CONFIG + 6) {
            /* net 配置区唯一字段:MAC 6B(OASIS §5.1.4+特性位 5 */
            return (u64)vnet_mac[off - VIRTIO_REG_CONFIG];
        }
        return 0UL;
    }
}

void virtio_net_mmio_write(struct eshine_vm *vm, u32 vmid, u64 off, u64 val)
{
    u64 daif = vnet_lock();

    (void)vmid;
    if (vm->vnet.attached && vm->vmid == vmid &&
        (vmid == 2 || (vmid == 0 && vnet_link_enabled)))
        vnet_write(vm, off, val);
    vnet_unlock(daif);
}

u64 virtio_net_mmio_read(struct eshine_vm *vm, u32 vmid, u64 off)
{
    u64 daif = vnet_lock();
    u64 value = 0;

    if (vm->vnet.attached && vm->vmid == vmid &&
        (vmid == 2 || (vmid == 0 && vnet_link_enabled)))
        value = vnet_read(vm, vmid, off);

    vnet_unlock(daif);
    return value;
}

bool virtio_net_irq_ready(const struct eshine_vm *vm)
{
    /* VM0's sockets poll their RX ring. Linux uses the existing vIRQ. */
    if (vm->vmid != 2)
        return false;
    u64 daif = vnet_lock();
    bool pending = vnet_live(vm) && (vm->vnet.int_pend & 1u);

    vnet_unlock(daif);
    return pending;
}
