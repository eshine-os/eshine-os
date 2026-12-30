/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "drivers/include/virtio.h"
#include "kernel/include/util.h"
#include "kernel/include/vm.h"

#include "drivers/include/virtio_host.h"
#include "kernel/include/console.h"

static unsigned long blk_lock[ESHINE_MAX_VMS];
static bool blk_processing[ESHINE_MAX_VMS];
static u32 blk_gen[ESHINE_MAX_VMS];
static struct virtio_lat_stats blk_lat;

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
        u32 n = vt->vq.num;
        struct virtq_view q;
        u16 pending, head;
        u32 type = 0, data_len = 0;
        u64 sector = 0;
        u8 *data = NULL, *status = NULL;

        if (!n || !vt->vq.pfn)
            break;
        if (!virtq_map(vm, vt->vq.pfn, n, VIRTIO_QUEUE_MAX, &q) ||
            !virtq_avail_pending(&q, vt->vq.last_avail, &pending)) {
            vt->regs.status |= VIRTIO_STATUS_FAILED;
            dlog->bad_ring = true;
            if (*first_err_out == VIRTIO_IO_OK ||
                *first_err_out == VIRTIO_IO_BUSY)
                *first_err_out = VIRTIO_IO_BAD_REQ;
            break;
        }
        if (pending == 0u)
            break;

        head = q.avail[2 + (vt->vq.last_avail & (n - 1))];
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
            vt->vq.last_avail++;
            vt->regs.int_pend = 1u;
            continue;
        }

        if (vm->vmid == 2 && host_has_disk()) {
            u32 gen = blk_gen[vmid];
            u64 t_unlock = virtio_lat_now();
            enum virtio_io_rc hrc;

            virtio_spin_unlock(&blk_lock[vmid], *flags_inout);
            virtio_lat_record_phase(&blk_lat, VIRTIO_LAT_LOCK_HOLD,
                                    t_unlock - *t_lock_inout);
            virtio_lat_record_phase(&blk_lat, VIRTIO_LAT_IRQ_OFF,
                                    t_unlock - *t_lock_inout);

            hrc = host_block_rc(type, sector, data, data_len);

            *flags_inout = virtio_spin_lock(&blk_lock[vmid]);
            *t_lock_inout = virtio_lat_now();
            if (blk_gen[vmid] != gen || vm->vmid != vmid ||
                !virtio_ready(vt->regs.status) ||
                !virtq_map(vm, vt->vq.pfn, vt->vq.num,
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
            vt->vq.last_avail++;
            vt->regs.int_pend = 1u;
        } else {
            u8 *ptr = virtio_disk[vm->vmid] + sector * 512;

            if (type)
                memcpy(ptr, data, data_len);
            else
                memcpy(data, ptr, data_len);
            *status = 0u;
            virtq_push_used(&q, head, (!type ? data_len : 0u) + 1u);
            vt->vq.last_avail++;
            vt->regs.int_pend = 1u;
        }
    }

    blk_processing[vmid] = false;
}

static const struct virtio_caps blk_caps = {
    .device_id = 2u,
    .features = 0u,
    .queues = 1u,
    .queue_max = VIRTIO_QUEUE_MAX,
};

static void block_write(struct eshine_vm *vm, u64 off, u64 val)
{
    struct virtio_mmio *vt = &vm->virtio;

    switch (off) {
    case VIRTIO_REG_QUEUE_NOTIFY:
        /* Handled directly in virtio_mmio_write() so host I/O drops blk_lock. */
        return;
    case VIRTIO_REG_STATUS:
        if (!val) {
            blk_gen[vm->vmid]++;
            memset(vt, 0, sizeof(*vt));
        }
        vt->regs.status = virtio_status_write(vt->regs.status, val);
        return;
    default:
        virtio_regs_write(&vt->regs, &vt->vq, blk_caps, off, val);
    }
}

static u64 block_read(struct eshine_vm *vm, u32 vmid, u64 off)
{
    struct virtio_mmio *vt = &vm->virtio;

    if (off < VIRTIO_REG_CONFIG)
        return virtio_regs_read(&vt->regs, &vt->vq, blk_caps, off);
    if (off < VIRTIO_REG_CONFIG + 8) {
        /* Capacity is in 512-byte sectors. */
        u64 cap = capacity(vmid);
        return cap >> ((off - VIRTIO_REG_CONFIG) * 8);
    }
    return 0UL;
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
        flags = virtio_spin_lock(&blk_lock[vmid]);
        t_lock = virtio_lat_now();
        if (vm->vmid == vmid && (u32)val == 0u &&
            virtio_ready(vm->virtio.regs.status)) {
            virtio_process_avail(vm, vmid, &flags, &t_lock,
                                 &dlog, &rc, &detail);
        }
        t_unlock = virtio_lat_now();
        virtio_spin_unlock(&blk_lock[vmid], flags);

        virtio_lat_record_phase(&blk_lat, VIRTIO_LAT_LOCK_HOLD,
                                t_unlock - t_lock);
        virtio_lat_record_phase(&blk_lat, VIRTIO_LAT_IRQ_OFF,
                                t_unlock - t_lock);
        blk_flush_log(&dlog);
        virtio_lat_record_outcome(&blk_lat, rc,
                                  virtio_lat_now() - t_enter, detail, 0, 0);
        return;
    }
    u64 flags = virtio_spin_lock(&blk_lock[vmid]);
    if (vm->vmid == vmid)
        block_write(vm, off, val);
    virtio_spin_unlock(&blk_lock[vmid], flags);
}

u64 virtio_mmio_read(struct eshine_vm *vm, u32 vmid, u64 off)
{
    u64 flags = virtio_spin_lock(&blk_lock[vmid]);
    u64 value = block_read(vm, vmid, off);
    virtio_spin_unlock(&blk_lock[vmid], flags);
    return value;
}

bool virtio_irq_ready(const struct eshine_vm *vm)
{
    return virtio_ready(vm->virtio.regs.status) &&
           (vm->virtio.regs.int_pend & 1u) != 0u;
}
