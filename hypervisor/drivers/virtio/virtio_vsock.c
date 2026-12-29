/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "drivers/include/virtio_vsock.h"
#include "drivers/include/virtio.h"
#include "kernel/include/console.h"
#include "kernel/include/sched.h"
#include "kernel/include/util.h"
#include "kernel/include/vm.h"

/*
 * Clean-room EL2 VirtIO-vsock (device ID 19) with static fail-closed ACL
 * enforcement and cross-VM / host-endpoint streaming channels.
 * Zero dynamic allocation; every descriptor chain is bounded by virtio_vq.
 */

_Static_assert(sizeof(struct virtio_vsock_hdr) == 44,
               "virtio_vsock_hdr must be 44 bytes");

struct vsock_acl_rule {
    u64 src_cid;
    u64 dst_cid;
    u32 dst_port;
};

/*
 * Static fail-closed allowlist: any (src_cid, dst_cid, port) triple absent
 * from this table is rejected by default. VM1 (CID 4) has zero grants.
 */
static const struct vsock_acl_rule vsock_acl_allowlist[] = {
    { VIRTIO_VSOCK_CID_VM(0), VIRTIO_VSOCK_CID_VM(2), 5000u },
    { VIRTIO_VSOCK_CID_VM(2), VIRTIO_VSOCK_CID_VM(0), 5000u },
    { VIRTIO_VSOCK_CID_VM(0), VIRTIO_VSOCK_CID_HOST,  5001u },
    { VIRTIO_VSOCK_CID_VM(2), VIRTIO_VSOCK_CID_HOST,  5001u },
};

struct vsock_conn {
    bool active;
    u64 src_cid;
    u64 dst_cid;
    u32 src_port;
    u32 dst_port;
    u32 fwd_cnt;
};

static unsigned long vsock_lock;
static struct virtio_lat_stats vsock_lat;
static struct vsock_conn vsock_conns[VIRTIO_VSOCK_MAX_CONNS];
static u64 global_acl_allowed;
static u64 global_acl_denied;
static u8 vsock_scratch[sizeof(struct virtio_vsock_hdr) +
                        VIRTIO_VSOCK_MAX_PAYLOAD];

#define VSOCK_DEFER_LOG_MAX 8u

struct vsock_deny_ev {
    u64 src_cid;
    u64 dst_cid;
    u32 dst_port;
    const char *reason;
};

struct vsock_defer_log {
    struct vsock_deny_ev ev[VSOCK_DEFER_LOG_MAX];
    u32 count;
    u32 dropped;
};

const struct virtio_lat_stats *virtio_vsock_lat_stats(void)
{
    return &vsock_lat;
}

bool virtio_vsock_acl_allowed(u64 src_cid, u64 dst_cid, u32 dst_port)
{
    u32 n = (u32)(sizeof(vsock_acl_allowlist) / sizeof(vsock_acl_allowlist[0]));

    for (u32 i = 0; i < n; i++) {
        if (vsock_acl_allowlist[i].src_cid == src_cid &&
            vsock_acl_allowlist[i].dst_cid == dst_cid &&
            vsock_acl_allowlist[i].dst_port == dst_port)
            return true;
    }
    return false;
}

static bool vsock_live(const struct virtio_vsock *vs)
{
    return virtio_ready(vs->status);
}

static struct eshine_vm *vm_by_cid(u64 cid)
{
    if (cid < 3UL || cid >= 3UL + ESHINE_MAX_VMS)
        return NULL;
    return vm_of_vcpu(vm_vcpu((u32)(cid - 3UL)));
}

static struct vsock_conn *conn_find(u64 cid_a, u32 port_a,
                                    u64 cid_b, u32 port_b)
{
    for (u32 i = 0; i < VIRTIO_VSOCK_MAX_CONNS; i++) {
        struct vsock_conn *c = &vsock_conns[i];
        if (!c->active)
            continue;
        if ((c->src_cid == cid_a && c->src_port == port_a &&
             c->dst_cid == cid_b && c->dst_port == port_b) ||
            (c->src_cid == cid_b && c->src_port == port_b &&
             c->dst_cid == cid_a && c->dst_port == port_a))
            return c;
    }
    return NULL;
}

static struct vsock_conn *conn_open(u64 src_cid, u32 src_port,
                                    u64 dst_cid, u32 dst_port)
{
    struct vsock_conn *c = conn_find(src_cid, src_port, dst_cid, dst_port);

    if (c)
        return c;
    for (u32 i = 0; i < VIRTIO_VSOCK_MAX_CONNS; i++) {
        if (!vsock_conns[i].active) {
            c = &vsock_conns[i];
            memset(c, 0, sizeof(*c));
            c->active = true;
            c->src_cid = src_cid;
            c->dst_cid = dst_cid;
            c->src_port = src_port;
            c->dst_port = dst_port;
            return c;
        }
    }
    return NULL;
}

static void conn_close_for_cid(u64 cid)
{
    for (u32 i = 0; i < VIRTIO_VSOCK_MAX_CONNS; i++) {
        if (vsock_conns[i].active &&
            (vsock_conns[i].src_cid == cid || vsock_conns[i].dst_cid == cid))
            vsock_conns[i].active = false;
    }
}

static void vsock_drain_rx(struct eshine_vm *vm)
{
    struct virtio_vsock *vs = &vm->vsock;
    struct virtq_view q;
    u16 pending;

    if (!vsock_live(vs) || vs->rx_count == 0)
        return;
    if (!virtq_map(vm, vs->vq[0].pfn, vs->vq[0].num,
                   VIRTIO_VSOCK_QUEUE_MAX, &q) ||
        !virtq_avail_pending(&q, vs->vq[0].last_avail, &pending))
        return;

    while (vs->rx_count > 0 && pending > 0) {
        u16 head;
        u32 written = 0;
        const struct virtio_vsock_pkt *pkt = &vs->rx_fifo[vs->rx_head];
        u32 total = (u32)sizeof(pkt->hdr) + pkt->hdr.len;

        if (pkt->hdr.len > VIRTIO_VSOCK_MAX_PAYLOAD) {
            vs->rx_head = (vs->rx_head + 1u) % VIRTIO_VSOCK_RXQ_SLOTS;
            vs->rx_count--;
            continue;
        }
        if (!virtq_pop_head(&q, vs->vq[0].last_avail, &head)) {
            vs->bad_desc++;
            break;
        }
        memcpy(vsock_scratch, &pkt->hdr, sizeof(pkt->hdr));
        if (pkt->hdr.len > 0)
            memcpy(vsock_scratch + sizeof(pkt->hdr), pkt->data, pkt->hdr.len);
        if (virtq_chain_copy_to_guest(vm, &q, head, vsock_scratch,
                                      total, &written) &&
            written == total) {
            vs->rx_head = (vs->rx_head + 1u) % VIRTIO_VSOCK_RXQ_SLOTS;
            vs->rx_count--;
            vs->rx_pkts++;
            virtq_push_used(&q, head, written);
        } else {
            vs->bad_desc++;
            virtq_push_used(&q, head, 0);
        }
        vs->vq[0].last_avail++;
        pending--;
        vs->int_pend = 1u;
    }
}

static bool vsock_enqueue_rx(struct eshine_vm *dst,
                             const struct virtio_vsock_hdr *hdr,
                             const u8 *payload)
{
    struct virtio_vsock *vs;

    if (!dst || !hdr || hdr->len > VIRTIO_VSOCK_MAX_PAYLOAD)
        return false;
    vs = &dst->vsock;
    if (vs->rx_count >= VIRTIO_VSOCK_RXQ_SLOTS)
        return false;
    vs->rx_fifo[vs->rx_tail].hdr = *hdr;
    if (hdr->len > 0 && payload)
        memcpy(vs->rx_fifo[vs->rx_tail].data, payload, hdr->len);
    vs->rx_tail = (vs->rx_tail + 1u) % VIRTIO_VSOCK_RXQ_SLOTS;
    vs->rx_count++;
    vsock_drain_rx(dst);
    return true;
}

static void vsock_send_rst(struct eshine_vm *vm,
                           const struct virtio_vsock_hdr *req)
{
    struct virtio_vsock_hdr rst;

    memset(&rst, 0, sizeof(rst));
    rst.src_cid = req->dst_cid;
    rst.dst_cid = req->src_cid;
    rst.src_port = req->dst_port;
    rst.dst_port = req->src_port;
    rst.type = VIRTIO_VSOCK_TYPE_STREAM;
    rst.op = VIRTIO_VSOCK_OP_RST;
    (void)vsock_enqueue_rx(vm, &rst, NULL);
}

static void vsock_record_deny(struct virtio_vsock *vs,
                              u64 src_cid, u64 dst_cid, u32 dst_port,
                              const char *reason,
                              struct vsock_defer_log *dlog)
{
    vs->acl_denied++;
    global_acl_denied++;
    if (!dlog)
        return;
    if (dlog->count < VSOCK_DEFER_LOG_MAX) {
        struct vsock_deny_ev *ev = &dlog->ev[dlog->count++];

        ev->src_cid = src_cid;
        ev->dst_cid = dst_cid;
        ev->dst_port = dst_port;
        ev->reason = reason;
    } else {
        dlog->dropped++;
    }
}

static void vsock_flush_deny_log(const struct vsock_defer_log *dlog)
{
    u64 t0;

    if (!dlog || dlog->count == 0u)
        return;
    t0 = virtio_lat_now();
    for (u32 i = 0; i < dlog->count; i++) {
        const struct vsock_deny_ev *ev = &dlog->ev[i];

        console_puts("vsock: ACL DENY (");
        console_puts(ev->reason);
        console_puts(") src=");
        util_putdec((u32)ev->src_cid);
        console_puts(" dst=");
        util_putdec((u32)ev->dst_cid);
        console_puts(" port=");
        util_putdec(ev->dst_port);
        console_puts("\n");
    }
    virtio_lat_record_phase(&vsock_lat, VIRTIO_LAT_LOG_OUT,
                            virtio_lat_now() - t0);
}

static void vsock_handle_packet(struct eshine_vm *vm,
                                const struct virtio_vsock_hdr *hdr,
                                const u8 *payload,
                                struct vsock_defer_log *dlog)
{
    struct virtio_vsock *vs = &vm->vsock;
    u64 own_cid = VIRTIO_VSOCK_CID_VM(vm->vmid);
    struct vsock_conn *conn;

    if (hdr->type != VIRTIO_VSOCK_TYPE_STREAM) {
        vsock_send_rst(vm, hdr);
        return;
    }
    /* Anti-spoofing: guest cannot forge another VM's source CID. */
    if (hdr->src_cid != own_cid) {
        vsock_record_deny(vs, hdr->src_cid, hdr->dst_cid, hdr->dst_port,
                          "cid-spoof", dlog);
        vsock_send_rst(vm, hdr);
        return;
    }

    switch (hdr->op) {
    case VIRTIO_VSOCK_OP_REQUEST:
        if (!virtio_vsock_acl_allowed(own_cid, hdr->dst_cid, hdr->dst_port)) {
            vsock_record_deny(vs, own_cid, hdr->dst_cid, hdr->dst_port,
                              "default-deny", dlog);
            vsock_send_rst(vm, hdr);
            return;
        }
        conn = conn_open(own_cid, hdr->src_port, hdr->dst_cid, hdr->dst_port);
        if (!conn) {
            vsock_send_rst(vm, hdr);
            return;
        }
        vs->acl_allowed++;
        global_acl_allowed++;
        if (hdr->dst_cid == VIRTIO_VSOCK_CID_HOST) {
            struct virtio_vsock_hdr resp;

            memset(&resp, 0, sizeof(resp));
            resp.src_cid = VIRTIO_VSOCK_CID_HOST;
            resp.dst_cid = own_cid;
            resp.src_port = hdr->dst_port;
            resp.dst_port = hdr->src_port;
            resp.type = VIRTIO_VSOCK_TYPE_STREAM;
            resp.op = VIRTIO_VSOCK_OP_RESPONSE;
            resp.buf_alloc = 4096u;
            (void)vsock_enqueue_rx(vm, &resp, NULL);
        } else {
            struct eshine_vm *peer = vm_by_cid(hdr->dst_cid);
            if (!peer || !vsock_enqueue_rx(peer, hdr, NULL)) {
                conn->active = false;
                vsock_send_rst(vm, hdr);
            }
        }
        return;

    case VIRTIO_VSOCK_OP_RESPONSE:
        conn = conn_find(own_cid, hdr->src_port, hdr->dst_cid, hdr->dst_port);
        if (!conn) {
            vsock_record_deny(vs, own_cid, hdr->dst_cid, hdr->dst_port,
                              "no-conn", dlog);
            vsock_send_rst(vm, hdr);
            return;
        }
        if (hdr->dst_cid != VIRTIO_VSOCK_CID_HOST) {
            struct eshine_vm *peer = vm_by_cid(hdr->dst_cid);
            if (peer)
                (void)vsock_enqueue_rx(peer, hdr, NULL);
        }
        return;

    case VIRTIO_VSOCK_OP_RW:
        conn = conn_find(own_cid, hdr->src_port, hdr->dst_cid, hdr->dst_port);
        if (!conn) {
            vsock_record_deny(vs, own_cid, hdr->dst_cid, hdr->dst_port,
                              "unauth-rw", dlog);
            vsock_send_rst(vm, hdr);
            return;
        }
        conn->fwd_cnt += hdr->len;
        if (hdr->dst_cid == VIRTIO_VSOCK_CID_HOST) {
            struct virtio_vsock_hdr echo;

            memset(&echo, 0, sizeof(echo));
            echo.src_cid = VIRTIO_VSOCK_CID_HOST;
            echo.dst_cid = own_cid;
            echo.src_port = hdr->dst_port;
            echo.dst_port = hdr->src_port;
            echo.len = hdr->len;
            echo.type = VIRTIO_VSOCK_TYPE_STREAM;
            echo.op = VIRTIO_VSOCK_OP_RW;
            echo.buf_alloc = 4096u;
            echo.fwd_cnt = conn->fwd_cnt;
            (void)vsock_enqueue_rx(vm, &echo, payload);
        } else {
            struct eshine_vm *peer = vm_by_cid(hdr->dst_cid);
            if (!peer || !vsock_enqueue_rx(peer, hdr, payload))
                vsock_send_rst(vm, hdr);
        }
        return;

    case VIRTIO_VSOCK_OP_CREDIT_REQUEST:
    case VIRTIO_VSOCK_OP_CREDIT_UPDATE:
        conn = conn_find(own_cid, hdr->src_port, hdr->dst_cid, hdr->dst_port);
        if (!conn)
            return;
        if (hdr->dst_cid == VIRTIO_VSOCK_CID_HOST) {
            struct virtio_vsock_hdr cu;

            memset(&cu, 0, sizeof(cu));
            cu.src_cid = VIRTIO_VSOCK_CID_HOST;
            cu.dst_cid = own_cid;
            cu.src_port = hdr->dst_port;
            cu.dst_port = hdr->src_port;
            cu.type = VIRTIO_VSOCK_TYPE_STREAM;
            cu.op = VIRTIO_VSOCK_OP_CREDIT_UPDATE;
            cu.buf_alloc = 4096u;
            cu.fwd_cnt = conn->fwd_cnt;
            (void)vsock_enqueue_rx(vm, &cu, NULL);
        } else {
            struct eshine_vm *peer = vm_by_cid(hdr->dst_cid);
            if (peer)
                (void)vsock_enqueue_rx(peer, hdr, NULL);
        }
        return;

    case VIRTIO_VSOCK_OP_SHUTDOWN:
    case VIRTIO_VSOCK_OP_RST:
        conn = conn_find(own_cid, hdr->src_port, hdr->dst_cid, hdr->dst_port);
        if (conn)
            conn->active = false;
        if (hdr->dst_cid == VIRTIO_VSOCK_CID_HOST) {
            if (hdr->op == VIRTIO_VSOCK_OP_SHUTDOWN)
                vsock_send_rst(vm, hdr);
        } else {
            struct eshine_vm *peer = vm_by_cid(hdr->dst_cid);
            if (peer)
                (void)vsock_enqueue_rx(peer, hdr, NULL);
        }
        return;

    default:
        vsock_send_rst(vm, hdr);
        return;
    }
}

static void vsock_process_tx(struct eshine_vm *vm,
                             struct vsock_defer_log *dlog)
{
    struct virtio_vsock *vs = &vm->vsock;
    struct virtq_view q;
    u16 pending;

    if (!vsock_live(vs))
        return;
    if (!virtq_map(vm, vs->vq[1].pfn, vs->vq[1].num,
                   VIRTIO_VSOCK_QUEUE_MAX, &q) ||
        !virtq_avail_pending(&q, vs->vq[1].last_avail, &pending)) {
        vs->status |= VIRTIO_STATUS_FAILED;
        vs->bad_desc++;
        return;
    }

    while (pending--) {
        u16 head;
        u32 len = 0;

        if (!virtq_pop_head(&q, vs->vq[1].last_avail, &head)) {
            vs->bad_desc++;
            break;
        }
        if (virtq_chain_copy_from_guest(vm, &q, head, vsock_scratch,
                                        (u32)sizeof(vsock_scratch), &len) &&
            len >= sizeof(struct virtio_vsock_hdr)) {
            struct virtio_vsock_hdr hdr;

            memcpy(&hdr, vsock_scratch, sizeof(hdr));
            if (hdr.len <= VIRTIO_VSOCK_MAX_PAYLOAD &&
                hdr.len <= len - (u32)sizeof(hdr)) {
                vs->tx_pkts++;
                vsock_handle_packet(vm, &hdr, vsock_scratch + sizeof(hdr),
                                    dlog);
            } else {
                vs->bad_desc++;
            }
        } else {
            vs->bad_desc++;
        }
        virtq_push_used(&q, head, 0);
        vs->vq[1].last_avail++;
        vs->int_pend = 1u;
    }
}

static void vsock_write_locked(struct eshine_vm *vm, u64 off, u64 val,
                               struct vsock_defer_log *dlog)
{
    struct virtio_vsock *vs = &vm->vsock;

    switch (off) {
    case VIRTIO_REG_DEV_FEAT_SEL:
        vs->dev_feat_sel = (u32)val;
        return;
    case VIRTIO_REG_DRV_FEAT_SEL:
        vs->drv_feat_sel = (u32)val;
        return;
    case VIRTIO_REG_DRV_FEATURES:
        if (!vs->drv_feat_sel)
            vs->drv_features = 0u;
        return;
    case VIRTIO_REG_QUEUE_SEL:
        vs->queue_sel = (u32)val;
        return;
    case VIRTIO_REG_QUEUE_NUM:
        if (vs->queue_sel < VIRTIO_VSOCK_QUEUES &&
            virtq_size_valid((u32)val, VIRTIO_VSOCK_QUEUE_MAX))
            vs->vq[vs->queue_sel].num = (u32)val;
        else
            vs->status |= VIRTIO_STATUS_FAILED;
        return;
    case VIRTIO_REG_QUEUE_ALIGN:
        if ((u32)val == VIRTQ_PAGE_SIZE)
            vs->queue_align = (u32)val;
        else
            vs->status |= VIRTIO_STATUS_FAILED;
        return;
    case VIRTIO_REG_QUEUE_PFN:
        if (vs->queue_sel < VIRTIO_VSOCK_QUEUES) {
            vs->vq[vs->queue_sel].pfn = (u32)val;
            vs->vq[vs->queue_sel].last_avail = 0u;
        }
        return;
    case VIRTIO_REG_QUEUE_NOTIFY:
        if ((u32)val == 0u)
            vsock_drain_rx(vm);
        else if ((u32)val == 1u)
            vsock_process_tx(vm, dlog);
        return;
    case VIRTIO_REG_INT_ACK:
        vs->int_pend &= ~((u32)val & 1u);
        return;
    case VIRTIO_REG_STATUS:
        if (val == 0UL) {
            conn_close_for_cid(VIRTIO_VSOCK_CID_VM(vm->vmid));
            memset(vs, 0, sizeof(*vs));
        } else {
            vs->status = virtio_status_write(vs->status, val);
        }
        return;
    default:
        return;
    }
}

static u64 vsock_read_locked(const struct eshine_vm *vm, u64 off)
{
    const struct virtio_vsock *vs = &vm->vsock;

    switch (off) {
    case VIRTIO_REG_MAGIC:
        return 0x74726976UL;
    case VIRTIO_REG_VERSION:
        return 1UL;
    case VIRTIO_REG_DEVICE_ID:
        return VIRTIO_VSOCK_DEVICE_ID;
    case VIRTIO_REG_VENDOR_ID:
        return 0x4553UL;
    case VIRTIO_REG_DEV_FEATURES:
        return 0UL;
    case VIRTIO_REG_DEV_FEAT_SEL:
        return vs->dev_feat_sel;
    case VIRTIO_REG_DRV_FEAT_SEL:
        return vs->drv_feat_sel;
    case VIRTIO_REG_QUEUE_SEL:
        return vs->queue_sel;
    case VIRTIO_REG_QUEUE_NUM_MAX:
        return vs->queue_sel < VIRTIO_VSOCK_QUEUES
                   ? VIRTIO_VSOCK_QUEUE_MAX : 0UL;
    case VIRTIO_REG_QUEUE_PFN:
        return vs->queue_sel < VIRTIO_VSOCK_QUEUES
                   ? vs->vq[vs->queue_sel].pfn : 0UL;
    case VIRTIO_REG_INT_STATUS:
        return vs->int_pend & 1UL;
    case VIRTIO_REG_STATUS:
        return vs->status;
    case VIRTIO_REG_QUEUE_ALIGN:
        return vs->queue_align;
    default:
        if (off >= VIRTIO_REG_CONFIG && off < VIRTIO_REG_CONFIG + 8UL) {
            u64 cid = VIRTIO_VSOCK_CID_VM(vm->vmid);
            return cid >> ((off - VIRTIO_REG_CONFIG) * 8UL);
        }
        return 0UL;
    }
}

void virtio_vsock_reset(struct eshine_vm *vm)
{
    if (!vm || vm->vmid >= ESHINE_MAX_VMS)
        return;
    u64 flags = virtio_spin_lock(&vsock_lock);
    conn_close_for_cid(VIRTIO_VSOCK_CID_VM(vm->vmid));
    memset(&vm->vsock, 0, sizeof(vm->vsock));
    virtio_spin_unlock(&vsock_lock, flags);
}

void virtio_vsock_mmio_write(struct eshine_vm *vm, u32 vmid, u64 off, u64 val)
{
    struct vsock_defer_log dlog;
    u64 t_enter, t_lock, t_unlock, flags;
    enum virtio_io_rc rc = VIRTIO_IO_OK;
    u64 detail = 0;

    if (!vm || vmid >= ESHINE_MAX_VMS || vm->vmid != vmid)
        return;
    dlog.count = 0u;
    dlog.dropped = 0u;
    t_enter = virtio_lat_now();
    flags = virtio_spin_lock(&vsock_lock);
    t_lock = virtio_lat_now();
    vsock_write_locked(vm, off, val, &dlog);
    t_unlock = virtio_lat_now();
    virtio_spin_unlock(&vsock_lock, flags);

    virtio_lat_record_phase(&vsock_lat, VIRTIO_LAT_LOCK_HOLD,
                            t_unlock - t_lock);
    virtio_lat_record_phase(&vsock_lat, VIRTIO_LAT_IRQ_OFF,
                            t_unlock - t_lock);
    if (dlog.count > 0u) {
        rc = VIRTIO_IO_BAD_REQ;
        detail = dlog.ev[0].dst_port;
        vsock_flush_deny_log(&dlog);
    }
    virtio_lat_record_outcome(&vsock_lat, rc,
                              virtio_lat_now() - t_enter, detail, 0, 0);
}

u64 virtio_vsock_mmio_read(struct eshine_vm *vm, u32 vmid, u64 off)
{
    if (!vm || vmid >= ESHINE_MAX_VMS || vm->vmid != vmid)
        return 0UL;
    u64 flags = virtio_spin_lock(&vsock_lock);
    u64 ret = vsock_read_locked(vm, off);
    virtio_spin_unlock(&vsock_lock, flags);
    return ret;
}

bool virtio_vsock_irq_ready(const struct eshine_vm *vm)
{
    if (!vm || vm->vmid >= ESHINE_MAX_VMS)
        return false;
    u64 flags = virtio_spin_lock(&vsock_lock);
    bool ready = vsock_live(&vm->vsock) && ((vm->vsock.int_pend & 1u) != 0u);
    virtio_spin_unlock(&vsock_lock, flags);
    return ready;
}

void virtio_vsock_dump(void)
{
    u64 flags = virtio_spin_lock(&vsock_lock);
    u64 allow = global_acl_allowed;
    u64 deny = global_acl_denied;
    u32 active_c = 0;

    for (u32 i = 0; i < VIRTIO_VSOCK_MAX_CONNS; i++)
        if (vsock_conns[i].active)
            active_c++;
    virtio_spin_unlock(&vsock_lock, flags);

    console_puts("  vsock: acl_allow=");
    util_putdec((u32)allow);
    console_puts(" acl_deny=");
    util_putdec((u32)deny);
    console_puts(" active_conns=");
    util_putdec(active_c);
    console_puts("\n");
}
