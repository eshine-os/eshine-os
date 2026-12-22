/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "drivers/include/virtio_con.h"
#include "drivers/include/virtio.h"
#include "kernel/include/console.h"
#include "kernel/include/sched.h"
#include "kernel/include/util.h"
#include "kernel/include/vm.h"

/*
 * Clean-room EL2 multi-port VirtIO-Console (device ID 3).
 * Supports 2 isolated ports per VM:
 *   port 0: queues 0 (RX) / 1 (TX) — console port (/dev/hvc0, /dev/vport0p0)
 *   ctrl:   queues 2 (RX) / 3 (TX) — multi-port control channel
 *   port 1: queues 4 (RX) / 5 (TX) — auxiliary isolated port (/dev/vport0p1)
 * Also works in single-port mode when VIRTIO_CON_F_MULTIPORT is not negotiated.
 */

_Static_assert(sizeof(struct virtio_con_ctrl) == 8,
               "virtio_con_ctrl must be 8 bytes");

static unsigned long con_lock[ESHINE_MAX_VMS];
static u8 con_buffers[ESHINE_MAX_VMS][VIRTIO_CON_BUF_SZ];

/* Only VM2 control TX uses this synchronous service. con_lock[2]
 * protects the slot, its counters and all terminal side effects. */
#define CON_SERVICE_VM 2u

struct con_ticket {
    u64 generation, service, sequence;
    u32 vmid;
};

static struct {
    u64 service, sequence;
    struct con_ticket owner;
    struct virtio_con_ctrl payload;
    bool pending;
} con_request;

static bool con_claim(const struct eshine_vm *vm, struct con_ticket *ticket)
{
    u64 generation = vm_device_generation(vm);

    if (vm->vmid != CON_SERVICE_VM || !generation || con_request.pending ||
        !con_request.service || con_request.service == ~0UL ||
        con_request.sequence == ~0UL)
        return false;
    *ticket = (struct con_ticket){
        .vmid = vm->vmid,
        .generation = generation,
        .service = con_request.service,
        .sequence = ++con_request.sequence,
    };
    con_request.owner = *ticket;
    con_request.pending = true;
    return true;
}

static bool con_matches(const struct eshine_vm *vm, const struct con_ticket *ticket)
{
    const struct con_ticket *owner = &con_request.owner;

    return con_request.pending && vm->vmid == CON_SERVICE_VM &&
           ticket->vmid == vm->vmid && ticket->vmid == owner->vmid &&
           ticket->generation == vm_device_generation(vm) &&
           ticket->generation == owner->generation &&
           ticket->service == con_request.service &&
           ticket->service == owner->service &&
           ticket->sequence == owner->sequence;
}

/* Revoke the ticket before writeback. The lock stays held through
 * publishing the used entry, so reuse cannot overtake completion. */
static bool con_finish(const struct eshine_vm *vm, const struct con_ticket *ticket)
{
    if (!con_matches(vm, ticket))
        return false;
    con_request.pending = false;
    return true;
}

static void con_cancel_generation(const struct eshine_vm *vm)
{
    if (con_request.pending)
        con_finish(vm, &con_request.owner);
}

static void con_reset_locked(struct eshine_vm *vm)
{
    if (vm->vmid == CON_SERVICE_VM) {
        con_cancel_generation(vm);
        if (con_request.service != ~0UL)
            con_request.service++;
    }
    memset(&vm->vcon, 0, sizeof(vm->vcon));
}

static u32 port_rx_queue(u32 port)
{
    return port == 0u ? 0u : (2u * (port + 1u));
}

static bool queue_to_port_rx(u32 qid, u32 *port_out)
{
    if (qid == 0u) {
        *port_out = 0u;
        return true;
    }
    if (qid == 4u) {
        *port_out = 1u;
        return true;
    }
    return false;
}

static bool queue_to_port_tx(u32 qid, u32 *port_out)
{
    if (qid == 1u) {
        *port_out = 0u;
        return true;
    }
    if (qid == 5u) {
        *port_out = 1u;
        return true;
    }
    return false;
}

static bool con_live(const struct virtio_con *vc)
{
    return virtio_ready(vc->status);
}

static void ctrl_enqueue(struct virtio_con *vc, u32 id, u16 event, u16 value)
{
    if (vc->ctrl_count >= VIRTIO_CON_CTRL_FIFO_SZ)
        return;
    vc->ctrl_fifo[vc->ctrl_tail].id = id;
    vc->ctrl_fifo[vc->ctrl_tail].event = event;
    vc->ctrl_fifo[vc->ctrl_tail].value = value;
    vc->ctrl_tail = (vc->ctrl_tail + 1u) % VIRTIO_CON_CTRL_FIFO_SZ;
    vc->ctrl_count++;
}

static void ctrl_drain_rx(struct eshine_vm *vm)
{
    struct virtio_con *vc = &vm->vcon;
    struct virtq_view q;
    u16 pending;

    if (!con_live(vc) || !vc->ctrl_count)
        return;
    if (!virtq_map(vm, vc->vq[2].pfn, vc->vq[2].num, VIRTIO_CON_QUEUE_MAX, &q) ||
        !virtq_avail_pending(&q, vc->vq[2].last_avail, &pending))
        return;

    while (vc->ctrl_count > 0 && pending > 0) {
        u16 head;
        u32 written = 0;
        struct virtio_con_ctrl msg = vc->ctrl_fifo[vc->ctrl_head];

        if (!virtq_pop_head(&q, vc->vq[2].last_avail, &head)) {
            vc->bad_desc++;
            break;
        }
        if (virtq_chain_copy_to_guest(vm, &q, head, (const u8 *)&msg,
                                      (u32)sizeof(msg), &written) &&
            written == sizeof(msg)) {
            vc->ctrl_head = (vc->ctrl_head + 1u) % VIRTIO_CON_CTRL_FIFO_SZ;
            vc->ctrl_count--;
            virtq_push_used(&q, head, written);
        } else {
            vc->bad_desc++;
            virtq_push_used(&q, head, 0);
        }
        vc->vq[2].last_avail++;
        pending--;
        vc->int_pend = 1u;
    }
}

static void con_drain_port_rx(struct eshine_vm *vm, u32 port)
{
    u8 *con_scratch = con_buffers[vm->vmid];
    struct virtio_con *vc = &vm->vcon;
    struct virtio_con_port *p;
    u32 qid;
    struct virtq_view q;
    u16 pending;

    if (port >= VIRTIO_CON_MAX_PORTS || !con_live(vc))
        return;
    p = &vc->ports[port];
    if (!p->guest_open || p->rx_count == 0)
        return;
    qid = port_rx_queue(port);
    if (!virtq_map(vm, vc->vq[qid].pfn, vc->vq[qid].num,
                   VIRTIO_CON_QUEUE_MAX, &q) ||
        !virtq_avail_pending(&q, vc->vq[qid].last_avail, &pending))
        return;

    while (p->rx_count > 0 && pending > 0) {
        u16 head;
        u32 written = 0;
        u32 chunk = p->rx_count > VIRTIO_CON_BUF_SZ ? VIRTIO_CON_BUF_SZ
                                                    : p->rx_count;

        for (u32 i = 0; i < chunk; i++)
            con_scratch[i] = p->rx_buf[(p->rx_head + i) % VIRTIO_CON_BUF_SZ];

        if (!virtq_pop_head(&q, vc->vq[qid].last_avail, &head)) {
            vc->bad_desc++;
            break;
        }
        if (virtq_chain_copy_to_guest(vm, &q, head, con_scratch, chunk,
                                      &written)) {
            p->rx_head = (p->rx_head + written) % VIRTIO_CON_BUF_SZ;
            p->rx_count -= written;
            p->rx_bytes += written;
            virtq_push_used(&q, head, written);
        } else {
            vc->bad_desc++;
            virtq_push_used(&q, head, 0);
        }
        vc->vq[qid].last_avail++;
        pending--;
        vc->int_pend = 1u;
    }
}

static void con_process_ctrl_tx(struct eshine_vm *vm)
{
    struct virtio_con *vc = &vm->vcon;
    struct virtq_view q;
    u16 pending;

    if (!con_live(vc))
        return;
    if (!virtq_map(vm, vc->vq[3].pfn, vc->vq[3].num, VIRTIO_CON_QUEUE_MAX, &q) ||
        !virtq_avail_pending(&q, vc->vq[3].last_avail, &pending)) {
        vc->status |= VIRTIO_STATUS_FAILED;
        vc->bad_desc++;
        return;
    }

    while (pending--) {
        u16 head;
        u32 len = 0;
        struct virtio_con_ctrl msg;
        struct con_ticket ticket;
        bool serviced = vm->vmid == CON_SERVICE_VM;

        if (!virtq_pop_head(&q, vc->vq[3].last_avail, &head)) {
            vc->bad_desc++;
            break;
        }
        if (serviced && !con_claim(vm, &ticket))
            return;
        u8 *dst = serviced ? (u8 *)&con_request.payload : (u8 *)&msg;
        bool valid = virtq_chain_copy_from_guest(vm, &q, head, dst,
                                                 sizeof(msg), &len) &&
                     len == sizeof(msg);
        if (serviced && !con_finish(vm, &ticket))
            return;
        if (valid) {
            if (serviced)
                msg = con_request.payload;
            if (msg.event == VIRTIO_CON_DEVICE_READY && msg.value != 0u) {
                for (u32 pid = 0; pid < VIRTIO_CON_MAX_PORTS; pid++)
                    ctrl_enqueue(vc, pid, VIRTIO_CON_PORT_ADD, 1u);
            } else if (msg.event == VIRTIO_CON_PORT_READY &&
                       msg.id < VIRTIO_CON_MAX_PORTS && msg.value != 0u) {
                vc->ports[msg.id].ready = true;
                if (msg.id == 0u)
                    ctrl_enqueue(vc, msg.id, VIRTIO_CON_CONSOLE_PORT, 1u);
                ctrl_enqueue(vc, msg.id, VIRTIO_CON_PORT_OPEN, 1u);
            } else if (msg.event == VIRTIO_CON_PORT_OPEN &&
                       msg.id < VIRTIO_CON_MAX_PORTS) {
                vc->ports[msg.id].guest_open = (msg.value != 0u);
            }
        } else {
            vc->bad_desc++;
        }
        virtq_push_used(&q, head, 0);
        vc->vq[3].last_avail++;
        vc->int_pend = 1u;
    }
    ctrl_drain_rx(vm);
    for (u32 pid = 0; pid < VIRTIO_CON_MAX_PORTS; pid++) {
        if (vc->ports[pid].guest_open)
            con_drain_port_rx(vm, pid);
    }
}

static void con_process_port_tx(struct eshine_vm *vm, u32 qid, u32 port)
{
    u8 *con_scratch = con_buffers[vm->vmid];
    struct virtio_con *vc = &vm->vcon;
    struct virtio_con_port *p = &vc->ports[port];
    struct virtq_view q;
    u16 pending;

    if (!con_live(vc))
        return;
    if (!virtq_map(vm, vc->vq[qid].pfn, vc->vq[qid].num,
                   VIRTIO_CON_QUEUE_MAX, &q) ||
        !virtq_avail_pending(&q, vc->vq[qid].last_avail, &pending)) {
        vc->status |= VIRTIO_STATUS_FAILED;
        vc->bad_desc++;
        return;
    }

    while (pending--) {
        u16 head;
        u32 len = 0;

        if (!virtq_pop_head(&q, vc->vq[qid].last_avail, &head)) {
            vc->bad_desc++;
            break;
        }
        if (virtq_chain_copy_from_guest(vm, &q, head, con_scratch,
                                        VIRTIO_CON_BUF_SZ, &len)) {
            p->tx_bytes += len;
            /* Keep the most recent TX bytes in this port's isolated buffer. */
            if (len >= VIRTIO_CON_BUF_SZ) {
                memcpy(p->tx_buf, con_scratch + (len - VIRTIO_CON_BUF_SZ),
                       VIRTIO_CON_BUF_SZ);
                p->tx_len = VIRTIO_CON_BUF_SZ;
            } else if (p->tx_len + len <= VIRTIO_CON_BUF_SZ) {
                memcpy(p->tx_buf + p->tx_len, con_scratch, len);
                p->tx_len += len;
            } else {
                u32 drop = (p->tx_len + len) - VIRTIO_CON_BUF_SZ;
                u32 keep = p->tx_len - drop;
                for (u32 i = 0; i < keep; i++)
                    p->tx_buf[i] = p->tx_buf[drop + i];
                memcpy(p->tx_buf + keep, con_scratch, len);
                p->tx_len = VIRTIO_CON_BUF_SZ;
            }
        } else {
            vc->bad_desc++;
        }
        virtq_push_used(&q, head, 0);
        vc->vq[qid].last_avail++;
        vc->int_pend = 1u;
    }
}

static void con_write_locked(struct eshine_vm *vm, u64 off, u64 val)
{
    struct virtio_con *vc = &vm->vcon;
    u32 port;

    switch (off) {
    case VIRTIO_REG_DEV_FEAT_SEL:
        vc->dev_feat_sel = (u32)val;
        return;
    case VIRTIO_REG_DRV_FEAT_SEL:
        vc->drv_feat_sel = (u32)val;
        return;
    case VIRTIO_REG_DRV_FEATURES:
        if (!vc->drv_feat_sel)
            vc->drv_features = (u32)val & (u32)(VIRTIO_CON_F_SIZE | VIRTIO_CON_F_MULTIPORT);
        return;
    case VIRTIO_REG_QUEUE_SEL:
        vc->queue_sel = (u32)val;
        return;
    case VIRTIO_REG_QUEUE_NUM:
        if (vc->queue_sel < VIRTIO_CON_QUEUES &&
            virtq_size_valid((u32)val, VIRTIO_CON_QUEUE_MAX))
            vc->vq[vc->queue_sel].num = (u32)val;
        else
            vc->status |= VIRTIO_STATUS_FAILED;
        return;
    case VIRTIO_REG_QUEUE_ALIGN:
        if ((u32)val == VIRTQ_PAGE_SIZE)
            vc->queue_align = (u32)val;
        else
            vc->status |= VIRTIO_STATUS_FAILED;
        return;
    case VIRTIO_REG_QUEUE_PFN:
        if (vc->queue_sel < VIRTIO_CON_QUEUES) {
            vc->vq[vc->queue_sel].pfn = (u32)val;
            vc->vq[vc->queue_sel].last_avail = 0u;
        }
        return;
    case VIRTIO_REG_QUEUE_NOTIFY: {
        u32 qid = (u32)val;

        if (qid == 2u) {
            ctrl_drain_rx(vm);
        } else if (qid == 3u) {
            con_process_ctrl_tx(vm);
        } else if (queue_to_port_tx(qid, &port)) {
            con_process_port_tx(vm, qid, port);
        } else if (queue_to_port_rx(qid, &port)) {
            con_drain_port_rx(vm, port);
        }
        return;
    }
    case VIRTIO_REG_INT_ACK:
        vc->int_pend &= ~((u32)val & 1u);
        return;
    case VIRTIO_REG_STATUS:
        if (val == 0UL) {
            con_reset_locked(vm);
        } else {
            vc->status = virtio_status_write(vc->status, val);
            if (virtio_ready(vc->status) &&
                !(vc->drv_features & VIRTIO_CON_F_MULTIPORT)) {
                vc->ports[0].ready = true;
                vc->ports[0].guest_open = true;
            }
        }
        return;
    default:
        return;
    }
}

static u64 con_read_locked(const struct eshine_vm *vm, u64 off)
{
    const struct virtio_con *vc = &vm->vcon;
    static const u8 cfg[12] = {
        80u, 0u,                       /* cols = 80 */
        25u, 0u,                       /* rows = 25 */
        VIRTIO_CON_MAX_PORTS, 0u, 0u, 0u, /* max_nr_ports = 2 */
        0u, 0u, 0u, 0u                 /* emerg_wr */
    };

    switch (off) {
    case VIRTIO_REG_MAGIC:
        return 0x74726976UL;
    case VIRTIO_REG_VERSION:
        return 1UL;
    case VIRTIO_REG_DEVICE_ID:
        return VIRTIO_CON_DEVICE_ID;
    case VIRTIO_REG_VENDOR_ID:
        return 0x4553UL;
    case VIRTIO_REG_DEV_FEATURES:
        return vc->dev_feat_sel ? 0UL : (VIRTIO_CON_F_SIZE | VIRTIO_CON_F_MULTIPORT);
    case VIRTIO_REG_DEV_FEAT_SEL:
        return vc->dev_feat_sel;
    case VIRTIO_REG_DRV_FEAT_SEL:
        return vc->drv_feat_sel;
    case VIRTIO_REG_QUEUE_SEL:
        return vc->queue_sel;
    case VIRTIO_REG_QUEUE_NUM_MAX:
        return vc->queue_sel < VIRTIO_CON_QUEUES ? VIRTIO_CON_QUEUE_MAX : 0UL;
    case VIRTIO_REG_QUEUE_PFN:
        return vc->queue_sel < VIRTIO_CON_QUEUES
                   ? vc->vq[vc->queue_sel].pfn : 0UL;
    case VIRTIO_REG_INT_STATUS:
        return vc->int_pend & 1UL;
    case VIRTIO_REG_STATUS:
        return vc->status;
    case VIRTIO_REG_QUEUE_ALIGN:
        return vc->queue_align;
    default:
        if (off >= VIRTIO_REG_CONFIG && off < VIRTIO_REG_CONFIG + sizeof(cfg)) {
            u32 base = (u32)(off - VIRTIO_REG_CONFIG);
            u64 v = 0;

            for (u32 i = 0; i < 4u && base + i < sizeof(cfg); i++)
                v |= (u64)cfg[base + i] << (i * 8u);
            return v;
        }
        return 0UL;
    }
}

void virtio_con_reset(struct eshine_vm *vm)
{
    if (!vm || vm->vmid >= ESHINE_MAX_VMS)
        return;
    u64 flags = virtio_spin_lock(&con_lock[vm->vmid]);
    con_reset_locked(vm);
    virtio_spin_unlock(&con_lock[vm->vmid], flags);
}

void virtio_con_mmio_write(struct eshine_vm *vm, u32 vmid, u64 off, u64 val)
{
    if (!vm || vmid >= ESHINE_MAX_VMS || vm->vmid != vmid)
        return;
    u64 flags = virtio_spin_lock(&con_lock[vmid]);
    con_write_locked(vm, off, val);
    virtio_spin_unlock(&con_lock[vmid], flags);
}

u64 virtio_con_mmio_read(struct eshine_vm *vm, u32 vmid, u64 off)
{
    if (!vm || vmid >= ESHINE_MAX_VMS || vm->vmid != vmid)
        return 0UL;
    u64 flags = virtio_spin_lock(&con_lock[vmid]);
    u64 ret = con_read_locked(vm, off);
    virtio_spin_unlock(&con_lock[vmid], flags);
    return ret;
}

bool virtio_con_irq_ready(const struct eshine_vm *vm)
{
    if (!vm || vm->vmid >= ESHINE_MAX_VMS)
        return false;
    u64 flags = virtio_spin_lock(&con_lock[vm->vmid]);
    bool ready = con_live(&vm->vcon) && ((vm->vcon.int_pend & 1u) != 0u);
    virtio_spin_unlock(&con_lock[vm->vmid], flags);
    return ready;
}

bool virtio_con_push_rx(struct eshine_vm *vm, u32 port,
                        const u8 *data, u32 len)
{
    if (!vm || vm->vmid >= ESHINE_MAX_VMS || port >= VIRTIO_CON_MAX_PORTS ||
        !data || !len)
        return false;

    u64 flags = virtio_spin_lock(&con_lock[vm->vmid]);
    struct virtio_con_port *p = &vm->vcon.ports[port];
    u32 pushed = 0;

    for (u32 i = 0; i < len && p->rx_count < VIRTIO_CON_BUF_SZ; i++) {
        p->rx_buf[p->rx_tail] = data[i];
        p->rx_tail = (p->rx_tail + 1u) % VIRTIO_CON_BUF_SZ;
        p->rx_count++;
        pushed++;
    }
    con_drain_port_rx(vm, port);
    bool pending = (vm->vcon.int_pend & 1u) != 0u;
    virtio_spin_unlock(&con_lock[vm->vmid], flags);

    if (pending && vm->vmid == 2)
        sched_poke_cpu(1);
    return pushed == len;
}

void virtio_con_dump(u32 vmid)
{
    if (vmid >= ESHINE_MAX_VMS)
        return;
    struct eshine_vm *vm = vm_of_vcpu(vm_vcpu(vmid));
    u8 snap[VIRTIO_CON_MAX_PORTS][VIRTIO_CON_BUF_SZ];
    u32 snap_len[VIRTIO_CON_MAX_PORTS];
    u64 tx_b[VIRTIO_CON_MAX_PORTS], rx_b[VIRTIO_CON_MAX_PORTS];
    bool rdy[VIRTIO_CON_MAX_PORTS], opn[VIRTIO_CON_MAX_PORTS];
    u32 st;
    u64 bad;

    u64 flags = virtio_spin_lock(&con_lock[vmid]);
    st = vm->vcon.status;
    bad = vm->vcon.bad_desc;
    for (u32 i = 0; i < VIRTIO_CON_MAX_PORTS; i++) {
        rdy[i] = vm->vcon.ports[i].ready;
        opn[i] = vm->vcon.ports[i].guest_open;
        tx_b[i] = vm->vcon.ports[i].tx_bytes;
        rx_b[i] = vm->vcon.ports[i].rx_bytes;
        snap_len[i] = vm->vcon.ports[i].tx_len;
        if (snap_len[i] > VIRTIO_CON_BUF_SZ)
            snap_len[i] = VIRTIO_CON_BUF_SZ;
        memcpy(snap[i], vm->vcon.ports[i].tx_buf, snap_len[i]);
    }
    virtio_spin_unlock(&con_lock[vmid], flags);

    console_puts("  con[vm");
    util_putdec(vmid);
    console_puts("]: status=0x");
    console_puthex(st);
    console_puts(" bad=");
    util_putdec((u32)bad);
    console_puts("\n");
    for (u32 i = 0; i < VIRTIO_CON_MAX_PORTS; i++) {
        console_puts("    port");
        util_putdec(i);
        console_puts(": ready=");
        util_putdec(rdy[i] ? 1u : 0u);
        console_puts(" open=");
        util_putdec(opn[i] ? 1u : 0u);
        console_puts(" tx=");
        util_putdec((u32)tx_b[i]);
        console_puts(" rx=");
        util_putdec((u32)rx_b[i]);
        console_puts(" buf=\"");
        for (u32 k = 0; k < snap_len[i]; k++) {
            u8 c = snap[i][k];
            if (c >= 0x20u && c <= 0x7Eu && c != '"')
                console_putc((char)c);
            else if (c == '\n')
                console_putc(' ');
        }
        console_puts("\"\n");
    }
}
