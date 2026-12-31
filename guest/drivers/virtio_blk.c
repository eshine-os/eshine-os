/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include "virtio.h"

static char g_vq[8192] __attribute__((aligned(4096)));
#define g_desc  ((struct vq_desc *)(g_vq + 0))
#define g_avail ((struct vq_avail *)(g_vq + 128))
#define g_used  ((struct vq_used *)(g_vq + 4096))

struct blk_req {
    u32 type;
    u32 rsvd;
    u64 sector;
};

static struct blk_req g_hdr;
/* Quarantine the entire queue on timeout, including the device buffer. */
static u8 bounce[512];
static int ready;
static u8 g_stat;
static volatile unsigned int virtio_done;

int virtio_blk_init(void)
{
    u32 st;

    ready = 0;
    if (vr_read(VR_MAGIC) != VIRTIO_MAGIC ||
        vr_read(VR_VERSION) != VIRTIO_VERSION ||
        vr_read(VR_DEVICE_ID) != VIRTIO_DEVID_BLK)
        return 0;

    vr_write(VR_STATUS, 0);
    st = ST_ACKNOWLEDGE | ST_DRIVER;
    vr_write(VR_STATUS, st);

    vr_write(VR_DRV_FEATURES, 0);
    vr_write(VR_QUEUE_NUM, VRING_NUM);
    /* Set the alignment before publishing the queue address. */
    vr_write(VR_QUEUE_ALIGN, 4096u);
    vr_write(VR_QUEUE_PFN, (u32)((unsigned long)g_vq >> 12));

    g_avail->idx = 0;
    g_used->idx = 0;
    st |= ST_DRIVER_OK;
    vr_write(VR_STATUS, st);
    ready = vr_read(VR_STATUS) == st &&
            vr_read(VR_QUEUE_PFN) == (u32)((unsigned long)g_vq >> 12);
    return ready;
}

int virtio_blk_rw(u32 type, u64 sector, void *buf, u64 timeout)
{
    u16 idx = g_avail->idx & VRING_MASK;

    u8 *bytes = buf;
    unsigned int i;

    if (!ready || !timeout || type > 1)
        return -1;
    if (type)
        for (i = 0; i < sizeof(bounce); i++)
            bounce[i] = bytes[i];
    virtio_done = 0;
    g_hdr.type = type;
    g_hdr.rsvd = 0;
    g_hdr.sector = sector;
    g_stat = 0xff;

    g_desc[0].addr = (u64)(unsigned long)&g_hdr;
    g_desc[0].len = sizeof(g_hdr);
    g_desc[0].flags = VIRTQ_F_NEXT;
    g_desc[0].next = 1;
    g_desc[1].addr = (u64)(unsigned long)bounce;
    g_desc[1].len = 512;
    g_desc[1].flags = VIRTQ_F_NEXT;
    g_desc[1].next = 2;
    g_desc[2].addr = (u64)(unsigned long)&g_stat;
    g_desc[2].len = 1;
    g_desc[2].flags = 0;
    g_desc[2].next = 0;

    g_avail->ring[idx] = 0;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    g_avail->idx++;

    vr_write(VR_QUEUE_NOTIFY, 0);

    if (!guest_blk_wait(&virtio_done, timeout)) {
        ready = 0;
        return -2;
    }
    /* EL2 publishes the used entry after data and status. A successful
     * read accounts for one sector plus the status byte. */
    if (__atomic_load_n(&g_used->idx, __ATOMIC_ACQUIRE) != g_avail->idx ||
        g_used->e[idx].id != 0 ||
        g_used->e[idx].len != ((!type && !g_stat) ? sizeof(bounce) + 1 : 1)) {
        ready = 0;
        return -3;
    }
    if (!g_stat && !type)
        for (i = 0; i < sizeof(bounce); i++)
            bytes[i] = bounce[i];
    return g_stat;
}

void virtio_isr(void)
{
    if (vr_read(VR_INT_STATUS) & 1u) {
        vr_write(VR_INT_ACK, 1u);
        virtio_done = 1;
    }
}
