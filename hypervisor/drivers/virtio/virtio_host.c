/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "drivers/include/virtio_host.h"
#include "drivers/include/gicv3.h"
#include "kernel/include/util.h"
#include "kernel/include/console.h"

/* Legacy physical transports. Only EL2-owned addresses enter these rings.
 * Each queue has at most one outstanding chain, always headed by slot 0. */
#define HOST_READY (VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER | \
                    VIRTIO_STATUS_DRIVER_OK)
#define N 8
#define WRITE 2u
#define NEXT VIRTQ_DESC_F_NEXT
#define PAGE_SIZE_REG 0x28
#define SECTOR_SIZE 512u
struct host_queue {
    struct vq_desc desc[N];
    u16 flags, idx, ring[N], event;
    struct {
        u16 flags;
        volatile u16 idx;
        struct { u32 id, len; } ring[N];
    } used __attribute__((aligned(4096)));
    u16 seen;
    u32 id;
};

static struct host_queue diskq, rxq, txq;
static u64 disk, net;
static struct virtio_host_owner disk_owner, tx_owner, rx_owner;
static struct virtio_lat_stats host_blk_lat, host_net_lat;
static u32 hdr_len;
static u8 rx[2048], tx[2048], bounce[BLK_MAX_BYTES];
static struct { u32 type, reserved; u64 sector; } request;
static volatile u8 result;

const struct virtio_lat_stats *host_blk_lat_stats(void)
{
    return &host_blk_lat;
}

const struct virtio_lat_stats *host_net_lat_stats(void)
{
    return &host_net_lat;
}

static u32 rd(u64 base, u32 reg)
{
    return *(volatile u32 *)(base + reg);
}

static void wr(u64 base, u32 reg, u32 value)
{
    *(volatile u32 *)(base + reg) = value;
}

static bool setup(u64 base, struct host_queue *q, u32 id)
{
    wr(base, VIRTIO_REG_QUEUE_SEL, id);
    if (rd(base, VIRTIO_REG_QUEUE_NUM_MAX) < N)
        return false;
    memset(q, 0, sizeof(*q));
    q->id = id;
    q->flags = 1; /* Poll completions. */
    wr(base, VIRTIO_REG_QUEUE_NUM, N);
    wr(base, VIRTIO_REG_QUEUE_ALIGN, 4096);
    wr(base, VIRTIO_REG_QUEUE_PFN, (u64)q >> 12);
    return true;
}

static void submit(u64 base, struct host_queue *q)
{
    q->ring[q->idx % N] = 0;
    __asm__ volatile("dmb sy" ::: "memory");
    q->idx++;
    __asm__ volatile("dsb sy" ::: "memory");
    wr(base, VIRTIO_REG_QUEUE_NOTIFY, q->id);
}

enum completion { WAITING, COMPLETE, INVALID };

static enum completion done(u64 base, struct host_queue *q, u32 *length)
{
    u16 count = q->used.idx - q->seen;
    enum virtio_io_rc chk;

    if (!count)
        return WAITING;
    __asm__ volatile("dmb sy" ::: "memory");
    chk = virtio_host_check_used(count, q->used.ring[q->seen % N].id,
                                 0u, 0u, false);
    if (chk != VIRTIO_IO_OK)
        return INVALID;
    *length = q->used.ring[q->seen++ % N].len;
    wr(base, VIRTIO_REG_INT_ACK, 3);
    return COMPLETE;
}

static void log_quarantined(u64 base, struct virtio_lat_stats *st)
{
    u64 t0;

    if (!base)
        return;
    t0 = virtio_lat_now();
    console_puts("virtio reset unconfirmed, quarantined base=");
    console_puthex(base);
    console_puts("\n");
    virtio_lat_record_phase(st, VIRTIO_LAT_LOG_OUT, virtio_lat_now() - t0);
}

/* Legacy MMIO only. Never republish a PFN until reset and IRQ deassertion
 * are observed. DMA storage is static, EL2-only and stays pinned on failure. */
static bool reset_transport(u64 base, u64 *quarantined_base)
{
    wr(base, VIRTIO_REG_STATUS, 0);
    __asm__ volatile("dsb sy" ::: "memory");
    bool idle = !rd(base, VIRTIO_REG_STATUS) && !rd(base, VIRTIO_REG_INT_STATUS);
#ifdef PLAT_VIRTIO_INTID_BASE
    u32 slot = (base - PLAT_VIRTIO_MMIO_BASE) / 0x200UL;
    idle = idle && gicv3_quiesce_spi(PLAT_VIRTIO_INTID_BASE + slot);
#endif
    if (!idle) {
        if (quarantined_base)
            *quarantined_base = base;
        return false;
    }
    __asm__ volatile("dsb sy" ::: "memory");
    return true;
}

/* Only called with VM2 reserved and no admitted vCPU. RX may still be
 * posted even if the guest never initialized its virtual NIC. */
void host_io_stop(void)
{
    u64 q_net = 0, q_disk = 0;

    if (!net && !disk)
        return;
    if (net) {
        if (reset_transport(net, &q_net)) {
            net = 0;
            virtio_host_reset_owner(&tx_owner);
            virtio_host_reset_owner(&rx_owner);
        } else {
            log_quarantined(q_net, &host_net_lat);
        }
    }
    if (disk) {
        if (reset_transport(disk, &q_disk) &&
            !__atomic_load_n(&disk_owner.failed, __ATOMIC_ACQUIRE)) {
            disk = 0;
            virtio_host_reset_owner(&disk_owner);
        } else if (q_disk) {
            log_quarantined(q_disk, &host_blk_lat);
        }
    }
    if (!net && !disk)
        console_puts("vm2 host I/O stopped\n");
}

static enum virtio_io_rc transfer(u64 base, struct host_queue *q, u32 expected,
                                  struct virtio_lat_stats *st,
                                  bool *invalid_comp_out,
                                  u64 *quarantined_out,
                                  u64 *wait_ticks_out,
                                  u64 *limit_ticks_out)
{
    u64 start, now, freq;
    u32 length;

    if (invalid_comp_out)
        *invalid_comp_out = false;
    if (quarantined_out)
        *quarantined_out = 0;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(start));
    submit(base, q);
    do {
        enum completion state = done(base, q, &length);

        if (state == COMPLETE && length == expected) {
            now = virtio_lat_now();
            virtio_lat_record_phase(st, VIRTIO_LAT_HW_WAIT, now - start);
            if (wait_ticks_out)
                *wait_ticks_out = now - start;
            if (limit_ticks_out)
                *limit_ticks_out = freq;
            return VIRTIO_IO_OK;
        }
        if (state != WAITING) {
            now = virtio_lat_now();
            virtio_lat_record_phase(st, VIRTIO_LAT_HW_WAIT, now - start);
            if (invalid_comp_out && state == INVALID)
                *invalid_comp_out = true;
            if (wait_ticks_out)
                *wait_ticks_out = now - start;
            if (limit_ticks_out)
                *limit_ticks_out = freq;
            (void)reset_transport(base, quarantined_out);
            return VIRTIO_IO_INVALID_COMP;
        }
        __asm__ volatile("mrs %0, cntpct_el0" : "=r"(now));
    } while (now - start < freq);
    virtio_lat_record_phase(st, VIRTIO_LAT_HW_WAIT, now - start);
    if (wait_ticks_out)
        *wait_ticks_out = now - start;
    if (limit_ticks_out)
        *limit_ticks_out = freq;
    /* Caller blocks further submissions until retirement. */
    (void)reset_transport(base, quarantined_out);
    return VIRTIO_IO_TIMEOUT;
}

static void log_transfer_err(struct virtio_lat_stats *st,
                             enum virtio_io_rc rc,
                             bool invalid_comp,
                             u64 quarantined)
{
    u64 t0;

    if (rc == VIRTIO_IO_OK)
        return;
    t0 = virtio_lat_now();
    if (invalid_comp)
        console_puts("virtio invalid host completion\n");
    if (rc == VIRTIO_IO_TIMEOUT)
        console_puts("virtio host timeout\n");
    else
        console_puts("virtio host transfer rejected\n");
    virtio_lat_record_phase(st, VIRTIO_LAT_LOG_OUT, virtio_lat_now() - t0);
    if (quarantined)
        log_quarantined(quarantined, st);
}

bool host_io_start(void)
{
    /* A failed stop or timed-out disk must never fall back to RAM. */
    if (net || disk)
        return false;
    if (!PLAT_VIRTIO_MMIO_BASE)
        return true;
    for (u32 i = 0; i < 32; i++) {
        u64 base = PLAT_VIRTIO_MMIO_BASE + i * 0x200UL;
        u64 quarantined = 0;
        u32 id = rd(base, VIRTIO_REG_DEVICE_ID);
        if ((id != 1 && id != 2) || rd(base, VIRTIO_REG_MAGIC) != 0x74726976 ||
            rd(base, VIRTIO_REG_VERSION) != 1 || (id == 1 ? net : disk))
            continue;
        if (!reset_transport(base, &quarantined)) {
            log_quarantined(quarantined, id == 1 ? &host_net_lat : &host_blk_lat);
            host_io_stop();
            return false;
        }
        wr(base, VIRTIO_REG_STATUS, 1);
        wr(base, VIRTIO_REG_STATUS, 3);
        wr(base, VIRTIO_REG_DEV_FEAT_SEL, 0);
        u32 features = rd(base, VIRTIO_REG_DEV_FEATURES);
        u32 agreed = id == 1 ? features & VIRTIO_NET_F_MRG_RXBUF : 0;
        wr(base, VIRTIO_REG_DRV_FEAT_SEL, 0);
        wr(base, VIRTIO_REG_DRV_FEATURES, agreed);
        wr(base, PAGE_SIZE_REG, 4096);
        if (id == 2) {
            u64 cap = rd(base, VIRTIO_REG_CONFIG) |
                      ((u64)rd(base, VIRTIO_REG_CONFIG + 4) << 32);
            if (cap < BLK_END || (features & (1u << 5)) || !setup(base, &diskq, 0)) {
                console_puts("virtio disk rejected\n");
                if (!reset_transport(base, &quarantined))
                    log_quarantined(quarantined, &host_blk_lat);
                host_io_stop();
                return false;
            }
            virtio_host_reset_owner(&disk_owner);
            wr(base, VIRTIO_REG_STATUS, HOST_READY);
            disk = base;
            console_puts("vm2 persistent disk ready\n");
        } else if (setup(base, &rxq, 0) && setup(base, &txq, 1)) {
            virtio_host_reset_owner(&tx_owner);
            virtio_host_reset_owner(&rx_owner);
            net = base;
            hdr_len = net_hdr_len(agreed);
            console_puts("vm2 external hdr_len=");
            console_puthex(hdr_len);
            console_puts("\n");
            wr(base, VIRTIO_REG_STATUS, HOST_READY);
            rxq.desc[0] = (struct vq_desc){(u64)rx, sizeof(rx), WRITE, 0};
            submit(net, &rxq);
        } else {
            console_puts("virtio net rejected\n");
            if (!reset_transport(base, &quarantined))
                log_quarantined(quarantined, &host_net_lat);
            host_io_stop();
            return false;
        }
    }
    return true;
}

bool host_has_disk(void) { return disk != 0; }
bool host_has_net(void) { return net != 0; }

enum virtio_io_rc host_block_rc(u32 type, u64 sector, u8 *data, u32 len)
{
    u64 t_enter = virtio_lat_now();
    u64 quarantined = 0, wait_ticks = 0, limit_ticks = 0;
    bool invalid_comp = false;
    enum virtio_io_rc rc;

    if (!disk || rd(disk, VIRTIO_REG_STATUS) != HOST_READY ||
        type > 1 ||
        !len || len > sizeof(bounce) || len % SECTOR_SIZE ||
        sector >= BLK_END - BLK_FIRST ||
        len / SECTOR_SIZE > BLK_END - BLK_FIRST - sector) {
        virtio_lat_record_outcome(&host_blk_lat, VIRTIO_IO_BAD_REQ,
                                  virtio_lat_now() - t_enter, sector, 0, 0);
        return VIRTIO_IO_BAD_REQ;
    }

    rc = virtio_host_try_claim(&disk_owner);
    if (rc != VIRTIO_IO_OK) {
        virtio_lat_record_outcome(&host_blk_lat, rc,
                                  virtio_lat_now() - t_enter, sector, 0, 0);
        return rc;
    }

    request.type = type;
    request.sector = BLK_FIRST + sector;
    result = 0xff;
    if (type)
        memcpy(bounce, data, len);
    diskq.desc[0] = (struct vq_desc){(u64)&request, sizeof(request), NEXT, 1};
    diskq.desc[1] = (struct vq_desc){(u64)bounce, len, NEXT | (type ? 0 : WRITE), 2};
    diskq.desc[2] = (struct vq_desc){(u64)&result, 1, WRITE, 0};
    rc = transfer(disk, &diskq, type ? 1 : len + 1, &host_blk_lat,
                  &invalid_comp, &quarantined, &wait_ticks, &limit_ticks);
    if (rc != VIRTIO_IO_OK) {
        /* Keep host_has_disk() true, but never reuse the failed queue. */
        virtio_host_release(&disk_owner, true);
        log_transfer_err(&host_blk_lat, rc, invalid_comp, quarantined);
        virtio_lat_record_outcome(&host_blk_lat, rc,
                                  virtio_lat_now() - t_enter, sector,
                                  wait_ticks, limit_ticks);
        return rc;
    }
    if (result) {
        virtio_host_release(&disk_owner, false);
        virtio_lat_record_outcome(&host_blk_lat, VIRTIO_IO_BAD_REQ,
                                  virtio_lat_now() - t_enter, sector,
                                  wait_ticks, limit_ticks);
        return VIRTIO_IO_BAD_REQ;
    }
    if (!type)
        memcpy(data, bounce, len);
    virtio_host_release(&disk_owner, false);
    virtio_lat_record_outcome(&host_blk_lat, VIRTIO_IO_OK,
                              virtio_lat_now() - t_enter, sector,
                              wait_ticks, limit_ticks);
    return VIRTIO_IO_OK;
}

bool host_block(u32 type, u64 sector, u8 *data, u32 len)
{
    return host_block_rc(type, sector, data, len) == VIRTIO_IO_OK;
}

enum virtio_io_rc host_send_rc(const u8 *frame, u32 len)
{
    u64 t_enter = virtio_lat_now();
    u64 quarantined = 0, wait_ticks = 0, limit_ticks = 0;
    bool invalid_comp = false;
    enum virtio_io_rc rc;

    if (!net || len > sizeof(tx) - hdr_len ||
        rd(net, VIRTIO_REG_STATUS) != HOST_READY) {
        virtio_lat_record_outcome(&host_net_lat, VIRTIO_IO_BAD_REQ,
                                  virtio_lat_now() - t_enter, len, 0, 0);
        return VIRTIO_IO_BAD_REQ;
    }
    rc = virtio_host_try_claim(&tx_owner);
    if (rc != VIRTIO_IO_OK) {
        virtio_lat_record_outcome(&host_net_lat, rc,
                                  virtio_lat_now() - t_enter, len, 0, 0);
        return rc;
    }
    memset(tx, 0, hdr_len);
    memcpy(tx + hdr_len, frame, len);
    txq.desc[0] = (struct vq_desc){(u64)tx, hdr_len + len, 0, 0};
    rc = transfer(net, &txq, 0, &host_net_lat, &invalid_comp, &quarantined,
                  &wait_ticks, &limit_ticks);
    if (rc != VIRTIO_IO_OK) {
        virtio_host_release(&tx_owner, true);
        __atomic_store_n(&rx_owner.failed, true, __ATOMIC_RELEASE);
        log_transfer_err(&host_net_lat, rc, invalid_comp, quarantined);
        virtio_lat_record_outcome(&host_net_lat, rc,
                                  virtio_lat_now() - t_enter, len,
                                  wait_ticks, limit_ticks);
        return rc;
    }
    virtio_host_release(&tx_owner, false);
    virtio_lat_record_outcome(&host_net_lat, VIRTIO_IO_OK,
                              virtio_lat_now() - t_enter, len,
                              wait_ticks, limit_ticks);
    return VIRTIO_IO_OK;
}

bool host_send(const u8 *frame, u32 len)
{
    return host_send_rc(frame, len) == VIRTIO_IO_OK;
}

void host_io_log_rx_err(bool invalid_comp, u64 quarantined_base)
{
    if (invalid_comp) {
        u64 t0 = virtio_lat_now();

        console_puts("virtio invalid host completion\n");
        virtio_lat_record_phase(&host_net_lat, VIRTIO_LAT_LOG_OUT,
                                virtio_lat_now() - t0);
    }
    if (quarantined_base)
        log_quarantined(quarantined_base, &host_net_lat);
}

enum virtio_io_rc host_receive_rc(u8 *frame, u32 max, u32 *out_bytes,
                                  bool *invalid_comp, u64 *quarantined_base)
{
    u64 t_enter = virtio_lat_now();
    u32 len, bytes = 0;
    enum virtio_io_rc rc;

    if (out_bytes)
        *out_bytes = 0;
    if (invalid_comp)
        *invalid_comp = false;
    if (quarantined_base)
        *quarantined_base = 0;
    if (!net || rd(net, VIRTIO_REG_STATUS) != HOST_READY)
        return VIRTIO_IO_BAD_REQ;
    rc = virtio_host_try_claim(&rx_owner);
    if (rc != VIRTIO_IO_OK)
        return rc;
    enum completion state = done(net, &rxq, &len);
    if (state == INVALID) {
        u64 quarantined = 0;

        (void)reset_transport(net, &quarantined);
        virtio_host_release(&rx_owner, true);
        __atomic_store_n(&tx_owner.failed, true, __ATOMIC_RELEASE);
        if (invalid_comp)
            *invalid_comp = true;
        if (quarantined_base)
            *quarantined_base = quarantined;
        virtio_lat_record_outcome(&host_net_lat, VIRTIO_IO_INVALID_COMP,
                                  virtio_lat_now() - t_enter, net, 0, 0);
        return VIRTIO_IO_INVALID_COMP;
    }
    if (state == COMPLETE) {
        if (len >= hdr_len + 14 && len <= sizeof(rx) && len - hdr_len <= max) {
            bytes = len - hdr_len;
            memcpy(frame, rx + hdr_len, bytes);
        }
        submit(net, &rxq);
        virtio_host_release(&rx_owner, false);
        if (out_bytes)
            *out_bytes = bytes;
        virtio_lat_record_outcome(&host_net_lat, VIRTIO_IO_OK,
                                  virtio_lat_now() - t_enter, bytes, 0, 0);
        return VIRTIO_IO_OK;
    }
    virtio_host_release(&rx_owner, false);
    return VIRTIO_IO_BUSY;
}

u32 host_receive(u8 *frame, u32 max)
{
    u32 bytes = 0;
    bool invalid_comp = false;
    u64 quarantined = 0;

    (void)host_receive_rc(frame, max, &bytes, &invalid_comp, &quarantined);
    host_io_log_rx_err(invalid_comp, quarantined);
    return bytes;
}
