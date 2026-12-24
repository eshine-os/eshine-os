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
static bool disk_failed, net_failed;
static u32 hdr_len;
static u8 rx[2048], tx[2048], bounce[BLK_MAX_BYTES];
static struct { u32 type, reserved; u64 sector; } request;
static volatile u8 result;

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
    if (!count)
        return WAITING;
    __asm__ volatile("dmb sy" ::: "memory");
    if (count != 1 || q->used.ring[q->seen % N].id != 0) {
        console_puts("virtio invalid host completion\n");
        return INVALID;
    }
    *length = q->used.ring[q->seen++ % N].len;
    wr(base, VIRTIO_REG_INT_ACK, 3);
    return COMPLETE;
}

/* Legacy MMIO only. Never republish a PFN until reset and IRQ deassertion
 * are observed. DMA storage is static, EL2-only and stays pinned on failure. */
static bool reset_transport(u64 base)
{
    wr(base, VIRTIO_REG_STATUS, 0);
    __asm__ volatile("dsb sy" ::: "memory");
    bool idle = !rd(base, VIRTIO_REG_STATUS) && !rd(base, VIRTIO_REG_INT_STATUS);
#ifdef PLAT_VIRTIO_INTID_BASE
    u32 slot = (base - PLAT_VIRTIO_MMIO_BASE) / 0x200UL;
    idle = idle && gicv3_quiesce_spi(PLAT_VIRTIO_INTID_BASE + slot);
#endif
    if (!idle) {
        console_puts("virtio reset unconfirmed, quarantined base=");
        console_puthex(base);
        console_puts("\n");
        return false;
    }
    __asm__ volatile("dsb sy" ::: "memory");
    return true;
}

/* Only called with VM2 reserved and no admitted vCPU. RX may still be
 * posted even if the guest never initialized its virtual NIC. */
void host_io_stop(void)
{
    if (!net && !disk)
        return;
    if (net && reset_transport(net)) {
        net = 0;
        net_failed = false;
    }
    if (disk && reset_transport(disk) && !disk_failed)
        disk = 0;
    if (!net && !disk)
        console_puts("vm2 host I/O stopped\n");
}

static bool transfer(u64 base, struct host_queue *q, u32 expected)
{
    u64 start, now, freq;
    u32 length;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(start));
    submit(base, q);
    do {
        enum completion state = done(base, q, &length);
        if (state == COMPLETE && length == expected)
            return true;
        if (state != WAITING) {
            console_puts("virtio host transfer rejected\n");
            reset_transport(base);
            return false;
        }
        __asm__ volatile("mrs %0, cntpct_el0" : "=r"(now));
    } while (now - start < freq);
    /* Caller blocks further submissions until retirement. */
    reset_transport(base);
    console_puts("virtio host timeout\n");
    return false;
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
        u32 id = rd(base, VIRTIO_REG_DEVICE_ID);
        if ((id != 1 && id != 2) || rd(base, VIRTIO_REG_MAGIC) != 0x74726976 ||
            rd(base, VIRTIO_REG_VERSION) != 1 || (id == 1 ? net : disk))
            continue;
        if (!reset_transport(base)) {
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
                reset_transport(base);
                host_io_stop();
                return false;
            }
            wr(base, VIRTIO_REG_STATUS, HOST_READY);
            disk = base;
            console_puts("vm2 persistent disk ready\n");
        } else if (setup(base, &rxq, 0) && setup(base, &txq, 1)) {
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
            reset_transport(base);
            host_io_stop();
            return false;
        }
    }
    return true;
}

bool host_has_disk(void) { return disk != 0; }
bool host_has_net(void) { return net != 0; }

bool host_block(u32 type, u64 sector, u8 *data, u32 len)
{
    if (!disk || disk_failed || rd(disk, VIRTIO_REG_STATUS) != HOST_READY ||
        type > 1 ||
        !len || len > sizeof(bounce) || len % SECTOR_SIZE ||
        sector >= BLK_END - BLK_FIRST ||
        len / SECTOR_SIZE > BLK_END - BLK_FIRST - sector)
        return false;

    request.type = type;
    request.sector = BLK_FIRST + sector;
    result = 0xff;
    if (type)
        memcpy(bounce, data, len);
    diskq.desc[0] = (struct vq_desc){(u64)&request, sizeof(request), NEXT, 1};
    diskq.desc[1] = (struct vq_desc){(u64)bounce, len, NEXT | (type ? 0 : WRITE), 2};
    diskq.desc[2] = (struct vq_desc){(u64)&result, 1, WRITE, 0};
    if (!transfer(disk, &diskq, type ? 1 : len + 1)) {
        /* Keep host_has_disk() true, but never reuse the timed-out queue. */
        disk_failed = true;
        return false;
    }
    if (result)
        return false;
    if (!type)
        memcpy(data, bounce, len);
    return true;
}

bool host_send(const u8 *frame, u32 len)
{
    if (!net || net_failed || len > sizeof(tx) - hdr_len || rd(net, VIRTIO_REG_STATUS) != HOST_READY)
        return false;
    memset(tx, 0, hdr_len);
    memcpy(tx + hdr_len, frame, len);
    txq.desc[0] = (struct vq_desc){(u64)tx, hdr_len + len, 0, 0};
    net_failed = !transfer(net, &txq, 0);
    return !net_failed;
}

u32 host_receive(u8 *frame, u32 max)
{
    u32 len, bytes = 0;
    if (!net || net_failed || rd(net, VIRTIO_REG_STATUS) != HOST_READY)
        return 0;
    enum completion state = done(net, &rxq, &len);
    if (state == INVALID) {
        net_failed = true;
        reset_transport(net);
    } else if (state == COMPLETE) {
        if (len >= hdr_len + 14 && len <= sizeof(rx) && len - hdr_len <= max) {
            bytes = len - hdr_len;
            memcpy(frame, rx + hdr_len, bytes);
        }
        submit(net, &rxq);
    }
    return bytes;
}
