/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "drivers/include/virtio_rng.h"
#include "drivers/include/virtio.h"
#include "kernel/include/console.h"
#include "kernel/include/util.h"
#include "kernel/include/vm.h"

/*
 * Clean-room EL2 VirtIO-RNG (device ID 4) backed by a self-contained
 * RFC 8439 ChaCha20 + architectural timer jitter pool. Zero external
 * dependencies and zero dynamic allocation.
 */

static unsigned long rng_pool_lock;
static unsigned long rng_dev_lock[ESHINE_MAX_VMS];

static struct {
    u32 key[8];
    u32 counter;
    u64 reseeds;
    u64 total_bytes;
    bool seeded;
} el2_rng_pool;

static inline u32 rotl32(u32 x, unsigned int n)
{
    return (x << n) | (x >> (32u - n));
}

static inline void chacha_qr(u32 x[16], unsigned int a, unsigned int b,
                             unsigned int c, unsigned int d)
{
    x[a] += x[b]; x[d] = rotl32(x[d] ^ x[a], 16u);
    x[c] += x[d]; x[b] = rotl32(x[b] ^ x[c], 12u);
    x[a] += x[b]; x[d] = rotl32(x[d] ^ x[a], 8u);
    x[c] += x[d]; x[b] = rotl32(x[b] ^ x[c], 7u);
}

static void chacha20_block(u32 out[16], const u32 key[8],
                           u32 counter, const u32 nonce[3])
{
    u32 init[16] = {
        0x61707865u, 0x3320646eu, 0x79622d32u, 0x6b206574u,
        key[0], key[1], key[2], key[3], key[4], key[5], key[6], key[7],
        counter, nonce[0], nonce[1], nonce[2]
    };

    for (unsigned int i = 0; i < 16u; i++)
        out[i] = init[i];
    for (unsigned int r = 0; r < 10u; r++) {
        for (unsigned int i = 0; i < 4u; i++)
            chacha_qr(out, i, 4u + i, 8u + i, 12u + i);
        for (unsigned int i = 0; i < 4u; i++)
            chacha_qr(out, i, 4u + (i + 1u) % 4u,
                      8u + (i + 2u) % 4u, 12u + (i + 3u) % 4u);
    }
    for (unsigned int i = 0; i < 16u; i++)
        out[i] += init[i];
}

static void clear_block(u32 block[16])
{
    volatile u32 *p = block;

    for (unsigned int i = 0; i < 16u; i++)
        p[i] = 0;
}

static u64 read_cntpct(void)
{
    u64 v;

    __asm__ volatile("isb\n\tmrs %0, cntpct_el0" : "=r"(v) :: "memory");
    return v;
}

static u64 read_cntfrq(void)
{
    u64 v;

    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(v));
    return v;
}

static u64 read_mpidr(void)
{
    u64 v;

    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(v));
    return v;
}

/* Ratchet the key after every block for forward secrecy. Caller holds lock. */
static void pool_step_locked(u32 block[16], u32 domain)
{
    const u32 nonce[3] = {
        (u32)el2_rng_pool.reseeds,
        (u32)(el2_rng_pool.reseeds >> 32),
        domain
    };

    chacha20_block(block, el2_rng_pool.key, el2_rng_pool.counter++, nonce);
    for (unsigned int i = 0; i < 8u; i++)
        el2_rng_pool.key[i] = block[i];
}

static void pool_mix_jitter_locked(void)
{
    u64 sample[4];
    u32 block[16];

    sample[0] = read_cntpct();
    sample[1] = read_cntfrq() ^ read_mpidr();
    sample[2] = el2_rng_pool.total_bytes ^ (el2_rng_pool.reseeds << 16);
    sample[3] = 0;
    for (unsigned int i = 0; i < 16u; i++) {
        u64 t = read_cntpct();
        sample[3] = ((sample[3] << 7) | (sample[3] >> 57)) ^ t ^ (u64)i;
    }
    for (unsigned int i = 0; i < 4u; i++) {
        el2_rng_pool.key[2u * i] ^= (u32)sample[i];
        el2_rng_pool.key[2u * i + 1u] ^= (u32)(sample[i] >> 32);
    }
    el2_rng_pool.reseeds++;
    el2_rng_pool.counter = 0;
    el2_rng_pool.seeded = true;
    pool_step_locked(block, 1u);
    clear_block(block);
}

void virtio_rng_fill_bytes(u8 *out, u32 len)
{
    if (!out || !len)
        return;

    while (len > 0) {
        u32 block[16];
        u32 n = len > 32u ? 32u : len;
        u64 flags = virtio_spin_lock(&rng_pool_lock);

        if (!el2_rng_pool.seeded || el2_rng_pool.counter >= 64u)
            pool_mix_jitter_locked();
        /* Mix a fresh timer sample into the key on every output block. */
        el2_rng_pool.key[0] ^= (u32)read_cntpct();
        pool_step_locked(block, 0u);
        el2_rng_pool.total_bytes += n;
        virtio_spin_unlock(&rng_pool_lock, flags);

        for (u32 i = 0; i < n; i++)
            out[i] = (u8)(block[8u + (i >> 2)] >> (8u * (i & 3u)));
        clear_block(block);
        out += n;
        len -= n;
    }
}

static void rng_fill_cb(u8 *dst, u32 len, void *ctx)
{
    (void)ctx;
    virtio_rng_fill_bytes(dst, len);
}

static void rng_process_queue(struct eshine_vm *vm)
{
    struct virtio_rng *vr = &vm->vrng;
    struct virtq_view q;
    u16 pending;

    if (!virtio_ready(vr->status))
        return;
    if (!virtq_map(vm, vr->vq.pfn, vr->vq.num, VIRTIO_RNG_QUEUE_MAX, &q) ||
        !virtq_avail_pending(&q, vr->vq.last_avail, &pending)) {
        vr->status |= VIRTIO_STATUS_FAILED;
        vr->bad_desc++;
        return;
    }
    while (pending--) {
        u16 head;
        u32 written = 0;

        if (!virtq_pop_head(&q, vr->vq.last_avail, &head)) {
            vr->bad_desc++;
            vr->status |= VIRTIO_STATUS_FAILED;
            break;
        }
        if (virtq_chain_fill_guest(vm, &q, head, VIRTIO_RNG_MAX_REQ,
                                   rng_fill_cb, NULL, &written)) {
            vr->requests++;
            vr->bytes_served += written;
            virtq_push_used(&q, head, written);
        } else {
            vr->bad_desc++;
            virtq_push_used(&q, head, 0);
        }
        vr->vq.last_avail++;
    }
    vr->int_pend = 1u;
}

static void rng_write_locked(struct eshine_vm *vm, u64 off, u64 val)
{
    struct virtio_rng *vr = &vm->vrng;

    switch (off) {
    case VIRTIO_REG_DEV_FEAT_SEL:
        vr->dev_feat_sel = (u32)val;
        return;
    case VIRTIO_REG_DRV_FEAT_SEL:
        vr->drv_feat_sel = (u32)val;
        return;
    case VIRTIO_REG_DRV_FEATURES:
        if (!vr->drv_feat_sel)
            vr->drv_features = 0u;
        return;
    case VIRTIO_REG_QUEUE_SEL:
        vr->queue_sel = (u32)val;
        return;
    case VIRTIO_REG_QUEUE_NUM:
        if (vr->queue_sel == 0u &&
            virtq_size_valid((u32)val, VIRTIO_RNG_QUEUE_MAX))
            vr->vq.num = (u32)val;
        else
            vr->status |= VIRTIO_STATUS_FAILED;
        return;
    case VIRTIO_REG_QUEUE_ALIGN:
        if ((u32)val == VIRTQ_PAGE_SIZE)
            vr->queue_align = (u32)val;
        else
            vr->status |= VIRTIO_STATUS_FAILED;
        return;
    case VIRTIO_REG_QUEUE_PFN:
        if (vr->queue_sel == 0u) {
            vr->vq.pfn = (u32)val;
            vr->vq.last_avail = 0u;
        }
        return;
    case VIRTIO_REG_QUEUE_NOTIFY:
        if ((u32)val == 0u)
            rng_process_queue(vm);
        return;
    case VIRTIO_REG_INT_ACK:
        vr->int_pend &= ~((u32)val & 1u);
        return;
    case VIRTIO_REG_STATUS:
        if (val == 0UL) {
            u64 reqs = vr->requests;
            u64 bytes = vr->bytes_served;
            u64 bad = vr->bad_desc;

            memset(vr, 0, sizeof(*vr));
            vr->requests = reqs;
            vr->bytes_served = bytes;
            vr->bad_desc = bad;
        } else {
            vr->status = virtio_status_write(vr->status, val);
        }
        return;
    default:
        return;
    }
}

static u64 rng_read_locked(const struct eshine_vm *vm, u64 off)
{
    const struct virtio_rng *vr = &vm->vrng;

    switch (off) {
    case VIRTIO_REG_MAGIC:
        return 0x74726976UL;
    case VIRTIO_REG_VERSION:
        return 1UL;
    case VIRTIO_REG_DEVICE_ID:
        return VIRTIO_RNG_DEVICE_ID;
    case VIRTIO_REG_VENDOR_ID:
        return 0x4553UL;
    case VIRTIO_REG_DEV_FEATURES:
        return 0UL;
    case VIRTIO_REG_DEV_FEAT_SEL:
        return vr->dev_feat_sel;
    case VIRTIO_REG_DRV_FEAT_SEL:
        return vr->drv_feat_sel;
    case VIRTIO_REG_QUEUE_SEL:
        return vr->queue_sel;
    case VIRTIO_REG_QUEUE_NUM_MAX:
        return vr->queue_sel == 0u ? VIRTIO_RNG_QUEUE_MAX : 0UL;
    case VIRTIO_REG_QUEUE_PFN:
        return vr->queue_sel == 0u ? vr->vq.pfn : 0UL;
    case VIRTIO_REG_INT_STATUS:
        return vr->int_pend & 1UL;
    case VIRTIO_REG_STATUS:
        return vr->status;
    case VIRTIO_REG_QUEUE_ALIGN:
        return vr->queue_align;
    default:
        return 0UL;
    }
}

void virtio_rng_reset(struct eshine_vm *vm)
{
    if (!vm || vm->vmid >= ESHINE_MAX_VMS)
        return;
    u64 flags = virtio_spin_lock(&rng_dev_lock[vm->vmid]);
    memset(&vm->vrng, 0, sizeof(vm->vrng));
    virtio_spin_unlock(&rng_dev_lock[vm->vmid], flags);
}

void virtio_rng_mmio_write(struct eshine_vm *vm, u32 vmid, u64 off, u64 val)
{
    if (!vm || vmid >= ESHINE_MAX_VMS || vm->vmid != vmid)
        return;
    u64 flags = virtio_spin_lock(&rng_dev_lock[vmid]);
    rng_write_locked(vm, off, val);
    virtio_spin_unlock(&rng_dev_lock[vmid], flags);
}

u64 virtio_rng_mmio_read(struct eshine_vm *vm, u32 vmid, u64 off)
{
    if (!vm || vmid >= ESHINE_MAX_VMS || vm->vmid != vmid)
        return 0UL;
    u64 flags = virtio_spin_lock(&rng_dev_lock[vmid]);
    u64 ret = rng_read_locked(vm, off);
    virtio_spin_unlock(&rng_dev_lock[vmid], flags);
    return ret;
}

bool virtio_rng_irq_ready(const struct eshine_vm *vm)
{
    if (!vm || vm->vmid >= ESHINE_MAX_VMS)
        return false;
    u64 flags = virtio_spin_lock(&rng_dev_lock[vm->vmid]);
    bool ready = (virtio_ready(vm->vrng.status)) &&
                 ((vm->vrng.int_pend & 1u) != 0u);
    virtio_spin_unlock(&rng_dev_lock[vm->vmid], flags);
    return ready;
}

void virtio_rng_dump(u32 vmid)
{
    if (vmid >= ESHINE_MAX_VMS)
        return;
    struct eshine_vm *vm = vm_of_vcpu(vm_vcpu(vmid));
    u64 flags = virtio_spin_lock(&rng_dev_lock[vmid]);
    u32 st = vm->vrng.status;
    u64 reqs = vm->vrng.requests;
    u64 bytes = vm->vrng.bytes_served;
    u64 bad = vm->vrng.bad_desc;
    virtio_spin_unlock(&rng_dev_lock[vmid], flags);

    console_puts("  rng[vm");
    util_putdec(vmid);
    console_puts("]: status=0x");
    console_puthex(st);
    console_puts(" reqs=");
    util_putdec((u32)reqs);
    console_puts(" bytes=");
    util_putdec((u32)bytes);
    console_puts(" bad=");
    util_putdec((u32)bad);
    console_puts("\n");
}
