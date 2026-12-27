/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "drivers/include/virtio.h"
#include "kernel/include/util.h"
#include "kernel/include/vm.h"

#include "drivers/include/virtio_host.h"
#include "drivers/include/virtio_vsock.h"
#include "drivers/include/vuart.h"
#include "kernel/include/console.h"

#define PAGE 4096UL
#define VIRTIO_MAX_FRAME 1526u

static unsigned long blk_lock[ESHINE_MAX_VMS], ext_lock;
static bool blk_processing[ESHINE_MAX_VMS];
static u32 blk_gen[ESHINE_MAX_VMS];
static bool ext_tx_busy;
static u32 ext_gen;
static struct virtio_lat_stats blk_lat;
static struct virtio_net ext;
static u8 ext_frame[VIRTIO_MAX_FRAME];
static u8 ext_tx_frame[VIRTIO_MAX_FRAME];

#define BLK_DEFER_LOG_MAX 8u

struct blk_err_ev {
    u16 head;
    u64 sector;
};

struct blk_defer_log {
    bool bad_ring;
    struct blk_err_ev errs[BLK_DEFER_LOG_MAX];
    u32 count;
};

const struct virtio_lat_stats *virtio_blk_lat_stats(void)
{
    return &blk_lat;
}

static void blk_defer_push(struct blk_defer_log *dlog, u16 head, u64 sector)
{
    if (dlog && dlog->count < BLK_DEFER_LOG_MAX) {
        dlog->errs[dlog->count].head = head;
        dlog->errs[dlog->count].sector = sector;
        dlog->count++;
    }
}

static void blk_flush_log(const struct blk_defer_log *dlog)
{
    u64 t0;

    if (!dlog || (!dlog->bad_ring && dlog->count == 0u))
        return;
    t0 = virtio_lat_now();
    for (u32 i = 0; i < dlog->count; i++) {
        console_puts("blk IOERR head=");
        console_puthex(dlog->errs[i].head);
        console_puts(" sector=");
        console_puthex(dlog->errs[i].sector);
        console_puts("\n");
    }
    if (dlog->bad_ring)
        console_puts("blk IOERR invalid ring\n");
    virtio_lat_record_phase(&blk_lat, VIRTIO_LAT_LOG_OUT,
                            virtio_lat_now() - t0);
}

static void dump_lat_row(const char *name, const struct virtio_lat_stats *s)
{
    console_puts("  lat[");
    console_puts(name);
    console_puts("]: ok=");
    util_putdec((u32)__atomic_load_n(&s->calls_ok, __ATOMIC_RELAXED));
    console_puts(" busy=");
    util_putdec((u32)__atomic_load_n(&s->calls_busy, __ATOMIC_RELAXED));
    console_puts(" to=");
    util_putdec((u32)__atomic_load_n(&s->calls_timeout, __ATOMIC_RELAXED));
    console_puts(" err=");
    util_putdec((u32)__atomic_load_n(&s->calls_error, __ATOMIC_RELAXED));
    console_puts(" max_tot=0x");
    console_puthex(__atomic_load_n(&s->max_total_ticks, __ATOMIC_RELAXED));
    console_puts(" irq=0x");
    console_puthex(__atomic_load_n(&s->max_phase_ticks[VIRTIO_LAT_IRQ_OFF],
                                   __ATOMIC_RELAXED));
    console_puts(" lock=0x");
    console_puthex(__atomic_load_n(&s->max_phase_ticks[VIRTIO_LAT_LOCK_HOLD],
                                   __ATOMIC_RELAXED));
    console_puts(" hw=0x");
    console_puthex(__atomic_load_n(&s->max_phase_ticks[VIRTIO_LAT_HW_WAIT],
                                   __ATOMIC_RELAXED));
    console_puts(" log=0x");
    console_puthex(__atomic_load_n(&s->max_phase_ticks[VIRTIO_LAT_LOG_OUT],
                                   __ATOMIC_RELAXED));
    console_puts(" first_err=");
    util_putdec(__atomic_load_n(&s->first_err, __ATOMIC_RELAXED));
    console_puts(" to_last=0x");
    console_puthex(__atomic_load_n(&s->timeout_ticks_last, __ATOMIC_RELAXED));
    console_puts(" to_lim=0x");
    console_puthex(__atomic_load_n(&s->timeout_limit_ticks, __ATOMIC_RELAXED));
    console_puts("\n");
}

void virtio_lat_dump(void)
{
    console_puts("vdev-lat:\n");
    dump_lat_row("host_blk", host_blk_lat_stats());
    dump_lat_row("host_net", host_net_lat_stats());
    dump_lat_row("blk", virtio_blk_lat_stats());
    dump_lat_row("vsock", virtio_vsock_lat_stats());
    dump_lat_row("vuart", vuart_lat_stats());
}

static u64 io_lock(unsigned long *word)
{
    return virtio_spin_lock(word);
}

static void io_unlock(unsigned long *word, u64 daif)
{
    virtio_spin_unlock(word, daif);
}

static u8 virtio_disk[ESHINE_MAX_VMS][VIRTIO_SECTORS * 512UL];

#define VIRTIO_BLK_S_IOERR 1u

static u64 capacity(u32 id)
{
    return id == 2 && host_has_disk() ? BLK_END - BLK_FIRST : VIRTIO_SECTORS;
}

/* Validate one block request chain without holding any lock for host I/O. */
static bool blk_decode_chain(struct eshine_vm *vm,
                             volatile struct vq_desc *table,
                             u32 n, u16 head,
                             u32 *type_out, u64 *sector_out,
                             u8 **data_out, u32 *len_out,
                             u8 **status_out)
{
    u32 id = vm->vmid;
    bool linux_guest = vm_is_linux(id);
    u64 cap = capacity(id);
    u32 type = 0;
    u64 sector = 0;

    *status_out = NULL;
    *sector_out = 0;
    if (head >= n)
        return false;
    struct vq_desc h = table[head];
    if (!(h.flags & 1) || h.next >= n)
        return false;
    struct vq_desc d = table[h.next];
    if (!(d.flags & 1) || d.next >= n)
        return false;
    struct vq_desc t = table[d.next];
    if (t.len != 1 || t.flags != (linux_guest ? 2 : 0))
        return false;
    u8 *status = (u8 *)vm_ipa_to_pa(vm, t.addr, 1);
    *status_out = status;
    if (!status || h.flags != 1 || h.len != 16 || !d.len ||
        d.len % 512 || d.len > BLK_MAX_BYTES)
        return false;
    u8 *hdr = (u8 *)vm_ipa_to_pa(vm, h.addr, h.len);
    u8 *data = (u8 *)vm_ipa_to_pa(vm, d.addr, d.len);
    if (!hdr || !data)
        return false;
    memcpy(&type, hdr, sizeof(type));
    memcpy(&sector, hdr + 8, sizeof(sector));
    *sector_out = sector;
    if (type > 1 || d.flags != (linux_guest && !type ? 3 : 1) ||
        sector >= cap || d.len / 512 > cap - sector)
        return false;
    *type_out = type;
    *data_out = data;
    *len_out = d.len;
    return true;
}

static void virtio_process_avail(struct eshine_vm *vm, u32 vmid,
                                 u64 *flags_inout, u64 *t_lock_inout,
                                 struct blk_defer_log *dlog,
                                 enum virtio_io_rc *first_err_out,
                                 u64 *first_detail_out)
{
    struct virtio_mmio *vt = &vm->virtio;

    if (blk_processing[vmid]) {
        if (*first_err_out == VIRTIO_IO_OK)
            *first_err_out = VIRTIO_IO_BUSY;
        return;
    }
    blk_processing[vmid] = true;

    for (;;) {
        u32 n = vt->queue_num;
        struct virtq_view q;
        u16 pending, head;
        u32 type = 0, data_len = 0;
        u64 sector = 0;
        u8 *data = NULL, *status = NULL;

        if (!n || !vt->queue_pfn)
            break;
        if (!virtq_map(vm, vt->queue_pfn, n, VIRTIO_QUEUE_MAX, &q) ||
            !virtq_avail_pending(&q, vt->last_avail, &pending)) {
            vt->status |= VIRTIO_STATUS_FAILED;
            dlog->bad_ring = true;
            if (*first_err_out == VIRTIO_IO_OK ||
                *first_err_out == VIRTIO_IO_BUSY)
                *first_err_out = VIRTIO_IO_BAD_REQ;
            break;
        }
        if (pending == 0u)
            break;

        head = q.avail[2 + (vt->last_avail & (n - 1))];
        if (!blk_decode_chain(vm, q.desc, n, head, &type, &sector,
                              &data, &data_len, &status)) {
            blk_defer_push(dlog, head, sector);
            if (*first_err_out == VIRTIO_IO_OK ||
                *first_err_out == VIRTIO_IO_BUSY) {
                *first_err_out = VIRTIO_IO_BAD_REQ;
                *first_detail_out = sector;
            }
            if (status) {
                *status = VIRTIO_BLK_S_IOERR;
                virtq_push_used(&q, head, 1u);
            } else {
                virtq_push_used(&q, head, 0u);
            }
            vt->last_avail++;
            vt->int_pend = 1u;
            continue;
        }

        if (vm->vmid == 2 && host_has_disk()) {
            u32 gen = blk_gen[vmid];
            u64 t_unlock = virtio_lat_now();
            enum virtio_io_rc hrc;

            io_unlock(&blk_lock[vmid], *flags_inout);
            virtio_lat_record_phase(&blk_lat, VIRTIO_LAT_LOCK_HOLD,
                                    t_unlock - *t_lock_inout);
            virtio_lat_record_phase(&blk_lat, VIRTIO_LAT_IRQ_OFF,
                                    t_unlock - *t_lock_inout);

            hrc = host_block_rc(type, sector, data, data_len);

            *flags_inout = io_lock(&blk_lock[vmid]);
            *t_lock_inout = virtio_lat_now();
            if (blk_gen[vmid] != gen || vm->vmid != vmid ||
                !virtio_ready(vt->status) ||
                !virtq_map(vm, vt->queue_pfn, vt->queue_num,
                           VIRTIO_QUEUE_MAX, &q)) {
                if (hrc != VIRTIO_IO_OK) {
                    blk_defer_push(dlog, head, sector);
                    if (*first_err_out == VIRTIO_IO_OK ||
                        *first_err_out == VIRTIO_IO_BUSY) {
                        *first_err_out = hrc;
                        *first_detail_out = sector;
                    }
                }
                break;
            }
            if (hrc == VIRTIO_IO_OK) {
                *status = 0u;
                virtq_push_used(&q, head, (!type ? data_len : 0u) + 1u);
            } else {
                blk_defer_push(dlog, head, sector);
                if (*first_err_out == VIRTIO_IO_OK ||
                    *first_err_out == VIRTIO_IO_BUSY) {
                    *first_err_out = hrc;
                    *first_detail_out = sector;
                }
                *status = VIRTIO_BLK_S_IOERR;
                virtq_push_used(&q, head, 1u);
            }
            vt->last_avail++;
            vt->int_pend = 1u;
        } else {
            u8 *ptr = virtio_disk[vm->vmid] + sector * 512;

            if (type)
                memcpy(ptr, data, data_len);
            else
                memcpy(data, ptr, data_len);
            *status = 0u;
            virtq_push_used(&q, head, (!type ? data_len : 0u) + 1u);
            vt->last_avail++;
            vt->int_pend = 1u;
        }
    }

    blk_processing[vmid] = false;
}

static void block_write(struct eshine_vm *vm, u64 off, u64 val)
{
    struct virtio_mmio *vt = &vm->virtio;

    switch (off) {
    case VIRTIO_REG_DEV_FEAT_SEL:
        vt->dev_feat_sel = (u32)val;
        return;
    case VIRTIO_REG_DRV_FEAT_SEL:
        vt->drv_feat_sel = (u32)val;
        return;
    case VIRTIO_REG_DRV_FEATURES:
        if (!vt->drv_feat_sel)
            vt->drv_features = 0u;
        return;
    case VIRTIO_REG_QUEUE_SEL:
        vt->queue_sel = (u32)val;
        return;
    case VIRTIO_REG_QUEUE_NUM:
        if (!vt->queue_sel && virtq_size_valid((u32)val, VIRTIO_QUEUE_MAX))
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
        if (vt->queue_sel)
            return;
        vt->queue_pfn = (u32)val;
        vt->last_avail = 0;
        return;
    case VIRTIO_REG_QUEUE_NOTIFY:
        /* Handled directly in virtio_mmio_write() so host I/O drops blk_lock. */
        return;
    case VIRTIO_REG_INT_ACK:
        vt->int_pend &= ~((u32)val & 1u);
        return;
    case VIRTIO_REG_STATUS:
        if (!val) {
            blk_gen[vm->vmid]++;
            memset(vt, 0, sizeof(*vt));
        }
        vt->status = virtio_status_write(vt->status, val);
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
        return vt->dev_feat_sel;
    case VIRTIO_REG_DRV_FEAT_SEL:
        return vt->drv_feat_sel;
    case VIRTIO_REG_QUEUE_SEL:
        return vt->queue_sel;
    case VIRTIO_REG_QUEUE_NUM_MAX:
        return vt->queue_sel ? 0UL : VIRTIO_QUEUE_MAX;
    case VIRTIO_REG_QUEUE_PFN:
        return vt->queue_sel ? 0UL : vt->queue_pfn;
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
    if (off == VIRTIO_REG_QUEUE_NOTIFY) {
        struct blk_defer_log dlog;
        enum virtio_io_rc rc = VIRTIO_IO_OK;
        u64 detail = 0;
        u64 t_enter = virtio_lat_now();
        u64 flags, t_lock, t_unlock;

        dlog.bad_ring = false;
        dlog.count = 0u;
        flags = io_lock(&blk_lock[vmid]);
        t_lock = virtio_lat_now();
        if (vm->vmid == vmid && (u32)val == 0u &&
            virtio_ready(vm->virtio.status)) {
            virtio_process_avail(vm, vmid, &flags, &t_lock,
                                 &dlog, &rc, &detail);
        }
        t_unlock = virtio_lat_now();
        io_unlock(&blk_lock[vmid], flags);

        virtio_lat_record_phase(&blk_lat, VIRTIO_LAT_LOCK_HOLD,
                                t_unlock - t_lock);
        virtio_lat_record_phase(&blk_lat, VIRTIO_LAT_IRQ_OFF,
                                t_unlock - t_lock);
        blk_flush_log(&dlog);
        virtio_lat_record_outcome(&blk_lat, rc,
                                  virtio_lat_now() - t_enter, detail, 0, 0);
        return;
    }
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
    return virtio_ready(vm->virtio.status) &&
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
        u64 flags = io_lock(&ext_lock);

        ext_gen++;
        memset(&ext, 0, sizeof(ext));
        io_unlock(&ext_lock, flags);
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
        io_unlock(&ext_lock, *flags_inout);

        if (len)
            rc = host_send_rc(ext_tx_frame, len);
        if (!len || rc != VIRTIO_IO_OK)
            console_puts("external TX dropped\n");

        *flags_inout = io_lock(&ext_lock);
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
    u64 flags = io_lock(&ext_lock);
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
    io_unlock(&ext_lock, flags);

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
    u64 flags = io_lock(&ext_lock);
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
    io_unlock(&ext_lock, flags);
    return ret;
}
