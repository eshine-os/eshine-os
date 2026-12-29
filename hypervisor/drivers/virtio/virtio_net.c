/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "drivers/include/virtio.h"
#include "kernel/include/util.h"
#include "kernel/include/vm.h"

#include "drivers/include/virtio_host.h"
#include "kernel/include/console.h"

#define VIRTIO_MAX_FRAME 1526u

static unsigned long ext_lock;
static bool ext_tx_busy;
static u32 ext_gen;
static struct virtio_net ext;
static u8 ext_frame[VIRTIO_MAX_FRAME];
static u8 ext_tx_frame[VIRTIO_MAX_FRAME];

#define VNET_DESC_WRITE  2u
#define VNET_DESC_FLAGS  (VIRTQ_DESC_F_NEXT | VNET_DESC_WRITE)

static const u8 rt_mac[6] = {0x52, 0x55, 0x0a, 0x00, 0x01, 0x58};
static const u8 linux_mac[6] = {0x52, 0x55, 0x0a, 0x00, 0x02, 0x58};
static u8 vnet_frame[VIRTIO_MAX_FRAME];
static unsigned long vnet_lock_word;
static bool vnet_link_enabled;

static u64 vnet_lock(void)
{
    return virtio_spin_lock(&vnet_lock_word);
}

static void vnet_unlock(u64 daif)
{
    virtio_spin_unlock(&vnet_lock_word, daif);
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

bool virtio_net_attach(struct eshine_vm *vm)
{
    if (vm->vmid == 2) {
        if (!host_io_start())
            return false;
        memset(&ext, 0, sizeof(ext));
        ext.attached = host_has_net();
    }
    u64 daif = vnet_lock();
    vm->vnet.attached = true;
    vnet_unlock(daif);
    return true;
}

void virtio_net_reset(struct eshine_vm *vm)
{
    u64 daif = vnet_lock();

    memset(&vm->vnet, 0, sizeof(vm->vnet));
    vnet_unlock(daif);
    if (vm->vmid == 2) {
        u64 flags = virtio_spin_lock(&ext_lock);

        ext_gen++;
        memset(&ext, 0, sizeof(ext));
        virtio_spin_unlock(&ext_lock, flags);
        host_io_stop();
    }
}

/* Only the device owner's private RAM is a valid DMA target. */
static void *vnet_dma(const struct eshine_vm *vm, u64 ipa, u64 bytes)
{
    return (void *)vm_ipa_to_pa(vm, ipa, bytes);
}

static bool vnet_queue(const struct eshine_vm *vm, u32 id,
                       const struct virtio_net *vn, struct virtq_view *queue)
{
    return id < VIRTIO_NET_QUEUES &&
           virtq_map(vm, vn->queue_pfn[id], vn->queue_num[id],
                     VIRTIO_NET_QUEUE_MAX, queue);
}

static void vnet_complete(struct virtio_net *vn, const struct virtq_view *q,
                          u32 queue, u16 head, u32 len)
{
    virtq_push_used(q, head, len);
    vn->last_avail[queue]++;
    vn->int_pend = 1u;
}

static bool vnet_live(const struct eshine_vm *vm)
{
    return vm->vnet.attached &&
           virtio_ready(vm->vnet.status);
}

static void vnet_deliver(struct eshine_vm *vm, u32 len)
{
    struct virtio_net *vn = &vm->vnet;
    struct virtq_view rx;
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
                           const struct virtq_view *tx, u16 head,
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
    struct virtq_view tx;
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

static void ext_tx(struct eshine_vm *vm, u64 *flags_inout)
{
    if (ext_tx_busy)
        return;
    ext_tx_busy = true;

    for (;;) {
        struct virtq_view tx;
        u16 last, count, head;
        u32 len, gen;
        enum virtio_io_rc rc = VIRTIO_IO_BAD_REQ;

        if (!ext.attached || !virtio_ready(ext.status) ||
            !vnet_queue(vm, VIRTIO_NET_TX, &ext, &tx))
            break;
        last = ext.last_avail[VIRTIO_NET_TX];
        count = tx.avail[1] - last;
        if (!count || count > tx.size)
            break;
        __asm__ volatile("dmb ishld" ::: "memory");
        head = tx.avail[2 + (last % tx.size)];
        len = vnet_read_frame(vm, &tx, head, ext_tx_frame,
                              net_hdr_len(ext.drv_features));
        gen = ext_gen;
        virtio_spin_unlock(&ext_lock, *flags_inout);

        if (len)
            rc = host_send_rc(ext_tx_frame, len);
        if (!len || rc != VIRTIO_IO_OK)
            console_puts("external TX dropped\n");

        *flags_inout = virtio_spin_lock(&ext_lock);
        if (ext_gen != gen || !ext.attached || !virtio_ready(ext.status) ||
            !vnet_queue(vm, VIRTIO_NET_TX, &ext, &tx))
            break;
        vnet_complete(&ext, &tx, VIRTIO_NET_TX, head, 0);
    }

    ext_tx_busy = false;
}

bool virtio_ext_pending(struct eshine_vm *vm)
{
    struct virtq_view rx;
    bool invalid_comp = false;
    bool bad_rx_desc = false;
    u64 quarantined = 0;

    if (vm->vmid != 2 || !ext.attached)
        return false;
    u64 flags = virtio_spin_lock(&ext_lock);
    u16 last = ext.last_avail[0];
    u16 count;
    if (virtio_ready(ext.status) &&
        vnet_queue(vm, 0, &ext, &rx) &&
        (count = (u16)(rx.avail[1] - last)) && count <= rx.size) {
        __asm__ volatile("dmb ishld" ::: "memory");
        u16 head = rx.avail[2 + last % rx.size];
        u32 len = 0;
        (void)host_receive_rc(ext_frame, sizeof(ext_frame), &len,
                              &invalid_comp, &quarantined);
        if (len && head < rx.size) {
            struct vq_desc d = rx.desc[head];
            u32 header = net_hdr_len(ext.drv_features);
            u8 *buf = vnet_dma(vm, d.addr, d.len);
            if (buf && d.flags == VNET_DESC_WRITE && d.len >= header + len) {
                memset(buf, 0, header);
                memcpy(buf + header, ext_frame, len);
                vnet_complete(&ext, &rx, 0, head, header + len);
            } else {
                bad_rx_desc = true;
                vnet_complete(&ext, &rx, 0, head, 0);
            }
        }
    }
    bool pending = virtio_ready(ext.status) && ext.int_pend != 0;
    virtio_spin_unlock(&ext_lock, flags);

    host_io_log_rx_err(invalid_comp, quarantined);
    if (bad_rx_desc)
        console_puts("external RX invalid descriptor\n");
    return pending;
}

static void vnet_write(struct eshine_vm *vm, struct virtio_net *vn, u64 off, u64 val)
{

    switch (off) {
    case VIRTIO_REG_DEV_FEAT_SEL:
        vn->dev_feat_sel = (u32)val;
        return;
    case VIRTIO_REG_DRV_FEAT_SEL:
        vn->drv_feat_sel = (u32)val;
        return;
    case VIRTIO_REG_DRV_FEATURES:
        if (!vn->drv_feat_sel)
            vn->drv_features = (u32)val & (u32)VIRTIO_NET_F_MAC;
        return;
    case VIRTIO_REG_QUEUE_SEL:
        vn->queue_sel = (u32)val;
        return;
    case VIRTIO_REG_QUEUE_NUM:
        if (vn->queue_sel < VIRTIO_NET_QUEUES &&
            virtq_size_valid((u32)val, vn == &ext ? VIRTIO_NET_QUEUE_MAX :
                                                    vnet_queue_max()))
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
        if ((u32)val == VIRTIO_NET_TX && vn != &ext)
            virtio_net_process_tx(vm);
        return;
    case VIRTIO_REG_INT_ACK:
        vn->int_pend &= ~((u32)val & 1u);
        return;
    case VIRTIO_REG_STATUS:
        if (val == 0) {
            if (vn == &ext)
                ext_gen++;
            memset(vn, 0, sizeof(*vn));
            vn->attached = true;   /* Guest reset leaves the port attached. */
        } else {
            vn->status = virtio_status_write(vn->status, val);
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
        return vn->dev_feat_sel ? 0UL : (VIRTIO_NET_F_MAC);
    case VIRTIO_REG_DEV_FEAT_SEL:
        return vn->dev_feat_sel;
    case VIRTIO_REG_DRV_FEAT_SEL:
        return vn->drv_feat_sel;
    case VIRTIO_REG_QUEUE_SEL:
        return vn->queue_sel;
    case VIRTIO_REG_QUEUE_NUM_MAX:
        if (vn->queue_sel >= VIRTIO_NET_QUEUES)
            return 0;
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
    u64 flags = virtio_spin_lock(&ext_lock);
    u64 ret = 0;
    if (vm->vmid == 2 && ext.attached) {
        if (write && off == VIRTIO_REG_QUEUE_NOTIFY &&
            (u32)val == VIRTIO_NET_TX)
            ext_tx(vm, &flags);
        else if (write)
            vnet_write(vm, &ext, off, val);
        else
            ret = vnet_read(&ext, 2, off);
    } else if (off == VIRTIO_REG_MAGIC) {
        ret = 0x74726976;
    } else if (off == VIRTIO_REG_VERSION) {
        ret = 1;
    }
    virtio_spin_unlock(&ext_lock, flags);
    return ret;
}
