/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "drivers/include/virtio.h"
#include "kernel/include/util.h"
#include "kernel/include/vm.h"

#include "drivers/include/virtio_host.h"
#include "kernel/include/console.h"

#define PAGE 4096UL
#define VIRTIO_MAX_FRAME 1526u

static unsigned long blk_lock[ESHINE_MAX_VMS], ext_lock;
static struct virtio_net ext;
static u8 ext_frame[VIRTIO_MAX_FRAME];

static u64 io_lock(unsigned long *word)
{
    u64 daif;

    __asm__ volatile("mrs %0, daif" : "=r"(daif));
    __asm__ volatile("msr daifset, #0xf" ::: "memory");
    for (;;) {
        unsigned long value;
        unsigned int busy;

        __asm__ volatile("ldaxr %0, [%1]" : "=r"(value)
                         : "r"(word) : "memory");
        if (!value) {
            __asm__ volatile("stxr %w0, %1, [%2]" : "=&r"(busy)
                             : "r"(1UL), "r"(word) : "memory");
            if (!busy)
                return daif;
        }
        __asm__ volatile("yield");
    }
}

static void io_unlock(unsigned long *word, u64 daif)
{
    __asm__ volatile("stlr %0, [%1]" :: "r"(0UL), "r"(word)
                     : "memory");
    __asm__ volatile("msr daif, %0" :: "r"(daif) : "memory");
}

static u64 desc_off(void)     { return 0UL; }
static u64 avail_off(u32 num) { return 16UL * num; }
static u64 used_off(u32 num)
{
    return (avail_off(num) + 6UL + 2UL * num + (PAGE - 1)) & ~(PAGE - 1);
}

static u8 virtio_disk[ESHINE_MAX_VMS][VIRTIO_SECTORS * 512UL];

/* Split used ring. The mapped size is derived from the owning queue. */
struct vq_used {
    u16 flags;
    u16 idx;
    struct { u32 id; u32 len; } e[];
};

#define VIRTIO_BLK_S_IOERR 1u

static u64 capacity(u32 id)
{
    return id == 2 && host_has_disk() ? BLK_END - BLK_FIRST : VIRTIO_SECTORS;
}

/* One data segment (SEG_MAX is not advertised). Snapshot each link once
 * before validation, including the status target for failed requests. */
static u32 block_request(struct eshine_vm *vm, volatile struct vq_desc *table,
                         u32 n, u16 head)
{
    u32 id = vm->vmid;
    u64 cap = capacity(id), sector = 0;
    u8 *status = NULL;
    u32 type, written = 0;
    bool ok = false;

    if (head >= n)
        goto finish;
    struct vq_desc h = table[head];
    if (!(h.flags & 1) || h.next >= n)
        goto finish;
    struct vq_desc d = table[h.next];
    if (!(d.flags & 1) || d.next >= n)
        goto finish;
    struct vq_desc t = table[d.next];
    if (t.len != 1 || t.flags != (id == 2 ? 2 : 0))
        goto finish;
    status = (u8 *)vm_ipa_to_pa(vm, t.addr, 1);
    if (!status || h.flags != 1 || h.len != 16 || !d.len ||
        d.len % 512 || d.len > BLK_MAX_BYTES)
        goto finish;
    u8 *hdr = (u8 *)vm_ipa_to_pa(vm, h.addr, h.len);
    u8 *data = (u8 *)vm_ipa_to_pa(vm, d.addr, d.len);
    if (!hdr || !data)
        goto finish;
    memcpy(&type, hdr, sizeof(type));
    memcpy(&sector, hdr + 8, sizeof(sector));
    if (type > 1 || d.flags != (id == 2 && !type ? 3 : 1) ||
        sector >= cap || d.len / 512 > cap - sector)
        goto finish;
    if (id == 2 && host_has_disk()) {
        ok = host_block(type, sector, data, d.len);
    } else {
        u8 *ptr = virtio_disk[id] + sector * 512;
        if (type)
            memcpy(ptr, data, d.len);
        else
            memcpy(data, ptr, d.len);
        ok = true;
    }
    if (ok && !type)
        written = d.len;
finish:
    if (!ok) {
        console_puts("blk IOERR head=");
        console_puthex(head);
        console_puts(" sector=");
        console_puthex(sector);
        console_puts("\n");
    }
    if (!status)
        return 0;
    *status = ok ? 0 : VIRTIO_BLK_S_IOERR;
    return written + 1;
}

static void virtio_process_avail(struct eshine_vm *vm)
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
    if (!desc || !avail || !used)
        goto bad_ring;
    avail_idx = avail[1];
    if ((u16)(avail_idx - vt->last_avail) > n)
        goto bad_ring;
    __asm__ volatile("dmb ishld" ::: "memory");
    while (vt->last_avail != avail_idx) {
        u16 head = avail[2 + (vt->last_avail & (n - 1))];
        u16 index = used->idx;
        u32 len = block_request(vm, desc, n, head);
        used->e[index & (n - 1)].id = head;
        used->e[index & (n - 1)].len = len;
        __asm__ volatile("dmb ishst" ::: "memory");
        used->idx = index + 1;
        vt->last_avail++;
    }
    vt->int_pend = 1u;
    return;
bad_ring:
    vt->status |= VIRTIO_STATUS_FAILED;
    console_puts("blk IOERR invalid ring\n");
}

static void block_write(struct eshine_vm *vm, u64 off, u64 val)
{
    struct virtio_mmio *vt = &vm->virtio;

    switch (off) {
    case VIRTIO_REG_DRV_FEATURES:
        vt->drv_features = (u32)val;
        return;
    case VIRTIO_REG_DRV_FEAT_SEL:
        return;
    case VIRTIO_REG_QUEUE_SEL:
        vt->queue_sel = (u32)val;
        return;
    case VIRTIO_REG_QUEUE_NUM:
        if (((u32)val & ((u32)val - 1u)) == 0u && (u32)val <= VIRTIO_QUEUE_MAX)
            vt->queue_num = (u32)val;
        else
            vt->status |= VIRTIO_STATUS_FAILED;
        return;
    /* The queue layout assumes 4 KiB alignment. */
    case VIRTIO_REG_QUEUE_ALIGN:
        if ((u32)val == 4096u)
            vt->queue_align = (u32)val;
        else
            vt->status |= VIRTIO_STATUS_FAILED;
        return;
    case VIRTIO_REG_QUEUE_PFN:
        vt->queue_pfn = (u32)val;
        vt->last_avail = 0;
        return;
    case VIRTIO_REG_QUEUE_NOTIFY:
        if ((u32)val == 0u)
            virtio_process_avail(vm);
        return;
    case VIRTIO_REG_INT_ACK:
        vt->int_pend &= ~((u32)val & 1u);
        return;
    case VIRTIO_REG_STATUS:
        if (!val)
            memset(vt, 0, sizeof(*vt));
        vt->status = (u32)val & 0xFFu;
        return;
    default:
        return;
    }
}

static u64 block_read(struct eshine_vm *vm, u32 vmid, u64 off)
{
    struct virtio_mmio *vt = &vm->virtio;

    switch (off) {
    case VIRTIO_REG_MAGIC:
        return 0x74726976UL;
    case VIRTIO_REG_VERSION:
        return 1UL;
    case VIRTIO_REG_DEVICE_ID:
        return 2UL;
    case VIRTIO_REG_VENDOR_ID:
        return 0x4553UL;
    case VIRTIO_REG_DEV_FEATURES:
        return 0UL;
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
            /* Capacity is in 512-byte sectors. */
            u64 cap = capacity(vmid);
            return cap >> ((off - VIRTIO_REG_CONFIG) * 8);
        }
        return 0UL;
    }
}

void virtio_mmio_write(struct eshine_vm *vm, u32 vmid, u64 off, u64 val)
{
    u64 flags = io_lock(&blk_lock[vmid]);
    if (vm->vmid == vmid)
        block_write(vm, off, val);
    io_unlock(&blk_lock[vmid], flags);
}

u64 virtio_mmio_read(struct eshine_vm *vm, u32 vmid, u64 off)
{
    u64 flags = io_lock(&blk_lock[vmid]);
    u64 value = block_read(vm, vmid, off);
    io_unlock(&blk_lock[vmid], flags);
    return value;
}

bool virtio_irq_ready(const struct eshine_vm *vm)
{
    return (vm->virtio.status & VIRTIO_STATUS_DRIVER_OK) != 0u &&
           (vm->virtio.int_pend & 1u) != 0u;
}

#define VNET_DESC_WRITE  2u
#define VNET_DESC_FLAGS  (VIRTQ_DESC_F_NEXT | VNET_DESC_WRITE)

static const u8 rt_mac[6] = {0x52, 0x55, 0x0a, 0x00, 0x01, 0x58};
static const u8 linux_mac[6] = {0x52, 0x55, 0x0a, 0x00, 0x02, 0x58};
static u8 vnet_frame[VIRTIO_MAX_FRAME];
static unsigned long vnet_lock_word;
static bool vnet_link_enabled;

static u64 vnet_lock(void)
{
    return io_lock(&vnet_lock_word);
}

static void vnet_unlock(u64 daif)
{
    io_unlock(&vnet_lock_word, daif);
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
    if (vm->vmid == 2) {
        host_io_start();
        memset(&ext, 0, sizeof(ext));
        ext.attached = host_has_net();
        /* Both trapped pages remain unmapped in Stage-2. */
        vm->devices[5] = vm->devices[4];
        vm->devices[5].ipa = VIRTIO_EXT_BASE;
        vm->devices[5].dev = VM_DEV_EXT;
        vm->n_dev = 6;
    }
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
    return (void *)vm_ipa_to_pa(vm, ipa, bytes);
}

static bool vnet_queue(const struct eshine_vm *vm, u32 id,
                       const struct virtio_net *vn, struct vnet_queue *queue)
{
    u64 base = (u64)vn->queue_pfn[id] << 12;
    u32 n = vn->queue_num[id];

    if (!base || !n || n > VIRTIO_NET_QUEUE_MAX || (n & (n - 1u)))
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

    u32 header = net_hdr_len(vn->drv_features);
    if (!vnet_live(vm) || !vnet_queue(vm, VIRTIO_NET_RX, vn, &rx))
        return;
    pending = (u16)(rx.avail[1] - last);
    if (!pending || pending > rx.size)
        return;
    __asm__ volatile("dmb ishld" ::: "memory");
    head = rx.avail[2 + (last & (rx.size - 1u))];
    if (head >= rx.size)
        return;
    desc = rx.desc[head];
    if (desc.flags != VNET_DESC_WRITE || desc.len < header + len)
        return;
    buf = vnet_dma(vm, desc.addr, header + len);
    if (!buf)
        return;
    memset(buf, 0, header);
    memcpy(buf + header, vnet_frame, len);
    vnet_complete(vn, &rx, VIRTIO_NET_RX, head, header + len);
}

static u32 vnet_read_frame(const struct eshine_vm *vm,
                           const struct vnet_queue *tx, u16 head,
                           u8 *frame, u32 header)
{
    u32 skip = header;
    u32 len = 0;

    for (u32 i = 0; i < tx->size; ++i) {
        struct vq_desc desc;
        const u8 *buf;
        u32 start;

        if (head >= tx->size)
            return 0;
        desc = tx->desc[head];
        if (desc.flags & ~VIRTQ_DESC_F_NEXT ||
            desc.len > VIRTIO_MAX_FRAME + header)
            return 0;
        if (desc.len) {
            buf = vnet_dma(vm, desc.addr, desc.len);
            if (!buf)
                return 0;
            start = desc.len < skip ? desc.len : skip;
            skip -= start;
            if (desc.len - start > VIRTIO_MAX_FRAME - len)
                return 0;
            memcpy(frame + len, buf + start, desc.len - start);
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

    if (!vnet_live(vm) || !vnet_queue(vm, VIRTIO_NET_TX, vn, &tx))
        return;
    last = vn->last_avail[VIRTIO_NET_TX];
    pending = (u16)(tx.avail[1] - last);
    if (pending > tx.size)
        return;
    __asm__ volatile("dmb ishld" ::: "memory");
    while (pending--) {
        u16 head = tx.avail[2 + (last++ & (tx.size - 1u))];
        u32 len = vnet_read_frame(vm, &tx, head, vnet_frame,
                                  net_hdr_len(vn->drv_features));

        if (len && vnet_link_enabled) {
            if (vnet_live(peer) && vnet_link_frame(vm->vmid))
                vnet_deliver(peer, len);
        } else if (len && !(vnet_frame[12] == 8u && vnet_frame[13] == 6u)) {
            vnet_deliver(vm, len);
        }
        vnet_complete(vn, &tx, VIRTIO_NET_TX, head, 0);
    }
}

static void ext_tx(struct eshine_vm *vm)
{
    struct vnet_queue tx;
    if (!(ext.status & VIRTIO_STATUS_DRIVER_OK) ||
        !vnet_queue(vm, VIRTIO_NET_TX, &ext, &tx))
        return;
    u16 last = ext.last_avail[VIRTIO_NET_TX];
    u16 count = tx.avail[1] - last;
    if (count > tx.size)
        return;
    __asm__ volatile("dmb ishld" ::: "memory");
    while (count--) {
        u16 head = tx.avail[2 + (last++ % tx.size)];
        u32 len = vnet_read_frame(vm, &tx, head, ext_frame,
                                  net_hdr_len(ext.drv_features));
        if (!len || !host_send(ext_frame, len))
            console_puts("external TX dropped\n");
        vnet_complete(&ext, &tx, VIRTIO_NET_TX, head, 0);
    }
}

bool virtio_ext_pending(struct eshine_vm *vm)
{
    struct vnet_queue rx;
    if (vm->vmid != 2 || !ext.attached)
        return false;
    u64 flags = io_lock(&ext_lock);
    u16 last = ext.last_avail[0];
    u16 count;
    if ((ext.status & VIRTIO_STATUS_DRIVER_OK) &&
        vnet_queue(vm, 0, &ext, &rx) &&
        (count = (u16)(rx.avail[1] - last)) && count <= rx.size) {
        __asm__ volatile("dmb ishld" ::: "memory");
        u16 head = rx.avail[2 + last % rx.size];
        u32 len = host_receive(ext_frame, sizeof(ext_frame));
        if (len && head < rx.size) {
            struct vq_desc d = rx.desc[head];
            u32 header = net_hdr_len(ext.drv_features);
            u8 *buf = vnet_dma(vm, d.addr, d.len);
            if (buf && d.flags == VNET_DESC_WRITE && d.len >= header + len) {
                memset(buf, 0, header);
                memcpy(buf + header, ext_frame, len);
                vnet_complete(&ext, &rx, 0, head, header + len);
            } else {
                console_puts("external RX invalid descriptor\n");
                vnet_complete(&ext, &rx, 0, head, 0);
            }
        }
    }
    bool pending = ext.int_pend != 0;
    io_unlock(&ext_lock, flags);
    return pending;
}

static void vnet_write(struct eshine_vm *vm, struct virtio_net *vn, u64 off, u64 val)
{

    switch (off) {
    case VIRTIO_REG_DRV_FEATURES:
        vn->drv_features = (u32)val & (u32)VIRTIO_NET_F_MAC;
        return;
    case VIRTIO_REG_DRV_FEAT_SEL:
        return;
    case VIRTIO_REG_QUEUE_SEL:
        vn->queue_sel = (u32)val;
        return;
    case VIRTIO_REG_QUEUE_NUM:
        if (((u32)val & ((u32)val - 1u)) == 0u &&
            (u32)val <= (vn == &ext ? VIRTIO_NET_QUEUE_MAX : vnet_queue_max()) &&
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
        if ((u32)val == VIRTIO_NET_TX) {
            if (vn == &ext)
                ext_tx(vm);
            else
                virtio_net_process_tx(vm);
        }
        return;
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

static u64 vnet_read(struct virtio_net *vn, u32 vmid, u64 off)
{
    const u8 *vnet_mac = vmid == 0 ? rt_mac : linux_mac;
    static const u8 external_mac[] = {0x52, 0x54, 0, 0x12, 0x34, 0x56};
    if (vn == &ext)
        vnet_mac = external_mac;

    switch (off) {
    case VIRTIO_REG_MAGIC:
        return 0x74726976UL;
    case VIRTIO_REG_VERSION:
        return 1UL;
    case VIRTIO_REG_DEVICE_ID:
        return 1UL;
    case VIRTIO_REG_VENDOR_ID:
        return 0x4553UL;
    case VIRTIO_REG_DEV_FEATURES:
        return VIRTIO_NET_F_MAC;
    case VIRTIO_REG_DEV_FEAT_SEL:
        return 0UL;
    case VIRTIO_REG_QUEUE_SEL:
        return vn->queue_sel;
    case VIRTIO_REG_QUEUE_NUM_MAX:
        return vn == &ext ? VIRTIO_NET_QUEUE_MAX : vnet_queue_max();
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
        vnet_write(vm, &vm->vnet, off, val);
    vnet_unlock(daif);
}

u64 virtio_net_mmio_read(struct eshine_vm *vm, u32 vmid, u64 off)
{
    u64 daif = vnet_lock();
    u64 value = 0;

    if (vm->vnet.attached && vm->vmid == vmid &&
        (vmid == 2 || (vmid == 0 && vnet_link_enabled)))
        value = vnet_read(&vm->vnet, vmid, off);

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

u64 virtio_ext_mmio(struct eshine_vm *vm, u64 off, bool write, u64 val)
{
    u64 flags = io_lock(&ext_lock);
    u64 ret = 0;
    if (vm->vmid == 2 && ext.attached) {
        if (write)
            vnet_write(vm, &ext, off, val);
        else
            ret = vnet_read(&ext, 2, off);
    } else if (off == VIRTIO_REG_MAGIC) {
        ret = 0x74726976;
    } else if (off == VIRTIO_REG_VERSION) {
        ret = 1;
    }
    io_unlock(&ext_lock, flags);
    return ret;
}
