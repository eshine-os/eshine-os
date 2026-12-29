/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "drivers/include/virtio_vsock.h"
#include "drivers/include/virtio.h"
#include "drivers/include/virtio_rng.h"
#include "drivers/include/virtio_con.h"
#include "kernel/include/console.h"
#include "kernel/include/util.h"
#include "kernel/include/vm.h"

/*
 * Self-contained EL2 verification harness invoked by host shell `vdev test`.
 * Uses a static scratch VM descriptor in EL2 .bss to exercise the real
 * shared bounded virtqueue helpers, virtio-rng, virtio-console, and
 * virtio-vsock MMIO + fail-closed ACL paths with zero dynamic allocation.
 */
#define SELFTEST_RAM_IPA  0x40000000UL
#define SELFTEST_RAM_SIZE (64UL * 1024UL)
#define SELFTEST_QNUM     8u

static u8 selftest_ram[SELFTEST_RAM_SIZE] __attribute__((aligned(4096)));
static struct eshine_vm selftest_vm;

struct test_ring_layout {
    struct vq_desc desc[SELFTEST_QNUM];
    u16 avail_flags;
    u16 avail_idx;
    u16 avail_ring[SELFTEST_QNUM];
    u16 avail_used_event;
    u8 pad[4096 - 16 * SELFTEST_QNUM - 6 - 2 * SELFTEST_QNUM];
    u16 used_flags;
    u16 used_idx;
    struct { u32 id; u32 len; } used_ring[SELFTEST_QNUM];
};

static u64 test_ipa(const void *ptr)
{
    return SELFTEST_RAM_IPA + (u64)((const u8 *)ptr - selftest_ram);
}

static void setup_selftest_vm(u32 vmid)
{
    memset(&selftest_vm, 0, sizeof(selftest_vm));
    memset(selftest_ram, 0, sizeof(selftest_ram));
    selftest_vm.vmid = vmid;
    selftest_vm.n_mem = 1u;
    selftest_vm.mem[0].ipa = SELFTEST_RAM_IPA;
    selftest_vm.mem[0].pa = (u64)selftest_ram;
    selftest_vm.mem[0].size = SELFTEST_RAM_SIZE;
    selftest_vm.mem[0].attr = S2_ATTR_NORMAL;
}

void virtio_ext_selftest(void)
{
    bool ok_vq = true;
    bool ok_rng = false;
    bool ok_con = false;
    bool ok_vsock = false;

    /* 1. Bounded virtqueue helper tests: circular chain & out-of-RAM GPA. */
    setup_selftest_vm(0u);
    {
        struct test_ring_layout *r = (struct test_ring_layout *)selftest_ram;
        struct virtq_view q;
        u8 tmp[64];
        u32 out_len = 0;

        ok_vq = ok_vq && virtq_map(&selftest_vm,
                                   (u32)(SELFTEST_RAM_IPA >> 12),
                                   SELFTEST_QNUM, 16u, &q);
        /* Circular chain 0 -> 1 -> 0 must fail cleanly without hanging. */
        r->desc[0].addr = test_ipa(selftest_ram + 16384);
        r->desc[0].len = 8u;
        r->desc[0].flags = VIRTQ_DESC_F_NEXT;
        r->desc[0].next = 1u;
        r->desc[1].addr = test_ipa(selftest_ram + 16384);
        r->desc[1].len = 8u;
        r->desc[1].flags = VIRTQ_DESC_F_NEXT;
        r->desc[1].next = 0u;
        ok_vq = ok_vq && !virtq_chain_copy_from_guest(&selftest_vm, &q, 0u,
                                                      tmp, sizeof(tmp),
                                                      &out_len);

        /* Out-of-Stage-2-RAM descriptor GPA must be rejected. */
        r->desc[2].addr = 0x90000000UL;
        r->desc[2].len = 16u;
        r->desc[2].flags = 0u;
        r->desc[2].next = 0u;
        ok_vq = ok_vq && !virtq_chain_copy_from_guest(&selftest_vm, &q, 2u,
                                                      tmp, sizeof(tmp),
                                                      &out_len);

        /* Out-of-RAM ring PFN must be rejected. */
        ok_vq = ok_vq && !virtq_map(&selftest_vm, 0x90000u,
                                    SELFTEST_QNUM, 16u, &q);
    }

    /* 2. VirtIO-RNG MMIO + virtqueue entropy verification. */
    setup_selftest_vm(0u);
    {
        struct test_ring_layout *r = (struct test_ring_layout *)selftest_ram;
        u8 *b0 = selftest_ram + 16384;
        u8 *b1 = selftest_ram + 16448;
        bool nz0 = false, nz1 = false, diff = false;

        if (virtio_rng_mmio_read(&selftest_vm, 0u, VIRTIO_REG_DEVICE_ID) ==
            VIRTIO_RNG_DEVICE_ID) {
            virtio_rng_mmio_write(&selftest_vm, 0u, VIRTIO_REG_STATUS, 0);
            virtio_rng_mmio_write(&selftest_vm, 0u, VIRTIO_REG_STATUS, 3);
            virtio_rng_mmio_write(&selftest_vm, 0u, VIRTIO_REG_QUEUE_SEL, 0);
            virtio_rng_mmio_write(&selftest_vm, 0u, VIRTIO_REG_QUEUE_NUM,
                                  SELFTEST_QNUM);
            virtio_rng_mmio_write(&selftest_vm, 0u, VIRTIO_REG_QUEUE_ALIGN,
                                  VIRTQ_PAGE_SIZE);
            virtio_rng_mmio_write(&selftest_vm, 0u, VIRTIO_REG_QUEUE_PFN,
                                  SELFTEST_RAM_IPA >> 12);
            virtio_rng_mmio_write(&selftest_vm, 0u, VIRTIO_REG_STATUS, 7);

            r->desc[0].addr = test_ipa(b0);
            r->desc[0].len = 32u;
            r->desc[0].flags = VIRTQ_DESC_F_WRITE;
            r->avail_ring[0] = 0u;
            r->avail_idx = 1u;
            virtio_rng_mmio_write(&selftest_vm, 0u, VIRTIO_REG_QUEUE_NOTIFY, 0);

            r->desc[1].addr = test_ipa(b1);
            r->desc[1].len = 32u;
            r->desc[1].flags = VIRTQ_DESC_F_WRITE;
            r->avail_ring[1] = 1u;
            r->avail_idx = 2u;
            virtio_rng_mmio_write(&selftest_vm, 0u, VIRTIO_REG_QUEUE_NOTIFY, 0);

            for (u32 i = 0; i < 32u; i++) {
                if (b0[i]) nz0 = true;
                if (b1[i]) nz1 = true;
                if (b0[i] != b1[i]) diff = true;
            }
            ok_rng = (r->used_idx == 2u && r->used_ring[0].len == 32u &&
                      r->used_ring[1].len == 32u && nz0 && nz1 && diff);
        }
    }

    /* 3. VirtIO-Console single-port TX/RX verification over MMIO. */
    setup_selftest_vm(0u);
    {
        struct test_ring_layout *rx = (struct test_ring_layout *)(selftest_ram + 0);
        struct test_ring_layout *tx = (struct test_ring_layout *)(selftest_ram + 8192);
        u8 *tx_data = selftest_ram + 16384;
        u8 *rx_data = selftest_ram + 16512;
        static const char msg_tx[] = "con-tx-ok";
        static const char msg_rx[] = "con-rx-ok";

        if (virtio_con_mmio_read(&selftest_vm, 0u, VIRTIO_REG_DEVICE_ID) ==
            VIRTIO_CON_DEVICE_ID) {
            virtio_con_mmio_write(&selftest_vm, 0u, VIRTIO_REG_STATUS, 0);
            virtio_con_mmio_write(&selftest_vm, 0u, VIRTIO_REG_STATUS, 3);
            virtio_con_mmio_write(&selftest_vm, 0u, VIRTIO_REG_DRV_FEATURES, 1);
            virtio_con_mmio_write(&selftest_vm, 0u, VIRTIO_REG_QUEUE_ALIGN,
                                  VIRTQ_PAGE_SIZE);
            virtio_con_mmio_write(&selftest_vm, 0u, VIRTIO_REG_QUEUE_SEL, 0);
            virtio_con_mmio_write(&selftest_vm, 0u, VIRTIO_REG_QUEUE_NUM,
                                  SELFTEST_QNUM);
            virtio_con_mmio_write(&selftest_vm, 0u, VIRTIO_REG_QUEUE_PFN,
                                  test_ipa(rx) >> 12);
            virtio_con_mmio_write(&selftest_vm, 0u, VIRTIO_REG_QUEUE_SEL, 1);
            virtio_con_mmio_write(&selftest_vm, 0u, VIRTIO_REG_QUEUE_NUM,
                                  SELFTEST_QNUM);
            virtio_con_mmio_write(&selftest_vm, 0u, VIRTIO_REG_QUEUE_PFN,
                                  test_ipa(tx) >> 12);
            virtio_con_mmio_write(&selftest_vm, 0u, VIRTIO_REG_STATUS, 7);

            memcpy(tx_data, msg_tx, 9u);
            tx->desc[0].addr = test_ipa(tx_data);
            tx->desc[0].len = 9u;
            tx->desc[0].flags = 0u;
            tx->avail_ring[0] = 0u;
            tx->avail_idx = 1u;
            virtio_con_mmio_write(&selftest_vm, 0u, VIRTIO_REG_QUEUE_NOTIFY, 1);

            rx->desc[0].addr = test_ipa(rx_data);
            rx->desc[0].len = 32u;
            rx->desc[0].flags = VIRTQ_DESC_F_WRITE;
            rx->avail_ring[0] = 0u;
            rx->avail_idx = 1u;
            (void)virtio_con_push_rx(&selftest_vm, 0u,
                                     (const u8 *)msg_rx, 9u);

            ok_con = (tx->used_idx == 1u &&
                      selftest_vm.vcon.ports[0].tx_bytes == 9u &&
                      rx->used_idx == 1u &&
                      rx->used_ring[0].len == 9u &&
                      strncmp((const char *)rx_data, msg_rx, 9u) == 0);
        }
    }

    /* 4. VirtIO-vsock streaming + fail-closed ACL verification. */
    setup_selftest_vm(0u);
    {
        struct test_ring_layout *rx = (struct test_ring_layout *)(selftest_ram + 0);
        struct test_ring_layout *tx = (struct test_ring_layout *)(selftest_ram + 8192);
        u8 *tx_buf = selftest_ram + 16384;
        u8 *rx_buf0 = selftest_ram + 18432;
        u8 *rx_buf1 = selftest_ram + 20480;
        u8 *rx_buf2 = selftest_ram + 22528;
        u8 *rx_buf3 = selftest_ram + 24576;
        struct virtio_vsock_hdr h, r0, r1, r2, r3;
        bool acl_static;

        acl_static = virtio_vsock_acl_allowed(3UL, 5UL, 5000u) &&
                     virtio_vsock_acl_allowed(5UL, 3UL, 5000u) &&
                     virtio_vsock_acl_allowed(3UL, 2UL, 5001u) &&
                     !virtio_vsock_acl_allowed(3UL, 5UL, 9999u) &&
                     !virtio_vsock_acl_allowed(4UL, 5UL, 5000u);

        virtio_vsock_mmio_write(&selftest_vm, 0u, VIRTIO_REG_STATUS, 0);
        virtio_vsock_mmio_write(&selftest_vm, 0u, VIRTIO_REG_STATUS, 3);
        virtio_vsock_mmio_write(&selftest_vm, 0u, VIRTIO_REG_QUEUE_ALIGN,
                                VIRTQ_PAGE_SIZE);
        virtio_vsock_mmio_write(&selftest_vm, 0u, VIRTIO_REG_QUEUE_SEL, 0);
        virtio_vsock_mmio_write(&selftest_vm, 0u, VIRTIO_REG_QUEUE_NUM,
                                SELFTEST_QNUM);
        virtio_vsock_mmio_write(&selftest_vm, 0u, VIRTIO_REG_QUEUE_PFN,
                                test_ipa(rx) >> 12);
        virtio_vsock_mmio_write(&selftest_vm, 0u, VIRTIO_REG_QUEUE_SEL, 1);
        virtio_vsock_mmio_write(&selftest_vm, 0u, VIRTIO_REG_QUEUE_NUM,
                                SELFTEST_QNUM);
        virtio_vsock_mmio_write(&selftest_vm, 0u, VIRTIO_REG_QUEUE_PFN,
                                test_ipa(tx) >> 12);
        virtio_vsock_mmio_write(&selftest_vm, 0u, VIRTIO_REG_STATUS, 7);

        /* Pre-post 4 RX buffers for responses/RSTs. */
        u8 *rbs[4] = { rx_buf0, rx_buf1, rx_buf2, rx_buf3 };
        for (u32 i = 0; i < 4u; i++) {
            rx->desc[i].addr = test_ipa(rbs[i]);
            rx->desc[i].len = 256u;
            rx->desc[i].flags = VIRTQ_DESC_F_WRITE;
            rx->avail_ring[i] = (u16)i;
        }
        rx->avail_idx = 4u;

        /* 4a: Allowed connect VM0(3) -> Host(2) port 5001 -> expect RESPONSE. */
        memset(&h, 0, sizeof(h));
        h.src_cid = 3UL; h.dst_cid = 2UL;
        h.src_port = 10001u; h.dst_port = 5001u;
        h.type = VIRTIO_VSOCK_TYPE_STREAM;
        h.op = VIRTIO_VSOCK_OP_REQUEST;
        memcpy(tx_buf, &h, sizeof(h));
        tx->desc[0].addr = test_ipa(tx_buf);
        tx->desc[0].len = sizeof(h);
        tx->desc[0].flags = 0u;
        tx->avail_ring[0] = 0u;
        tx->avail_idx = 1u;
        virtio_vsock_mmio_write(&selftest_vm, 0u, VIRTIO_REG_QUEUE_NOTIFY, 1);

        /* 4b: Streaming RW over established allowed channel -> expect echo. */
        h.op = VIRTIO_VSOCK_OP_RW;
        h.len = 10u;
        memcpy(tx_buf, &h, sizeof(h));
        memcpy(tx_buf + sizeof(h), "vsock-ping", 10u);
        tx->desc[1].addr = test_ipa(tx_buf);
        tx->desc[1].len = (u32)sizeof(h) + 10u;
        tx->desc[1].flags = 0u;
        tx->avail_ring[1] = 1u;
        tx->avail_idx = 2u;
        virtio_vsock_mmio_write(&selftest_vm, 0u, VIRTIO_REG_QUEUE_NOTIFY, 1);

        /* 4c: Unauthorized port (9999) -> expect RST + ACL deny count. */
        memset(&h, 0, sizeof(h));
        h.src_cid = 3UL; h.dst_cid = 5UL;
        h.src_port = 10002u; h.dst_port = 9999u;
        h.type = VIRTIO_VSOCK_TYPE_STREAM;
        h.op = VIRTIO_VSOCK_OP_REQUEST;
        memcpy(tx_buf, &h, sizeof(h));
        tx->desc[2].addr = test_ipa(tx_buf);
        tx->desc[2].len = sizeof(h);
        tx->desc[2].flags = 0u;
        tx->avail_ring[2] = 2u;
        tx->avail_idx = 3u;
        virtio_vsock_mmio_write(&selftest_vm, 0u, VIRTIO_REG_QUEUE_NOTIFY, 1);

        /* 4d: Spoofed src_cid (5 from VM0) -> expect RST + ACL deny count. */
        memset(&h, 0, sizeof(h));
        h.src_cid = 5UL; h.dst_cid = 3UL;
        h.src_port = 10003u; h.dst_port = 5000u;
        h.type = VIRTIO_VSOCK_TYPE_STREAM;
        h.op = VIRTIO_VSOCK_OP_REQUEST;
        memcpy(tx_buf, &h, sizeof(h));
        tx->desc[3].addr = test_ipa(tx_buf);
        tx->desc[3].len = sizeof(h);
        tx->desc[3].flags = 0u;
        tx->avail_ring[3] = 3u;
        tx->avail_idx = 4u;
        virtio_vsock_mmio_write(&selftest_vm, 0u, VIRTIO_REG_QUEUE_NOTIFY, 1);

        memcpy(&r0, rx_buf0, sizeof(r0));
        memcpy(&r1, rx_buf1, sizeof(r1));
        memcpy(&r2, rx_buf2, sizeof(r2));
        memcpy(&r3, rx_buf3, sizeof(r3));

        ok_vsock = acl_static &&
                   rx->used_idx == 4u &&
                   r0.op == VIRTIO_VSOCK_OP_RESPONSE &&
                   r1.op == VIRTIO_VSOCK_OP_RW && r1.len == 10u &&
                   strncmp((const char *)(rx_buf1 + sizeof(r1)),
                           "vsock-ping", 10u) == 0 &&
                   r2.op == VIRTIO_VSOCK_OP_RST &&
                   r3.op == VIRTIO_VSOCK_OP_RST &&
                   selftest_vm.vsock.acl_allowed >= 1u &&
                   selftest_vm.vsock.acl_denied >= 2u;

        /* Clean up test connection slots. */
        virtio_vsock_mmio_write(&selftest_vm, 0u, VIRTIO_REG_STATUS, 0);
    }

    console_puts("vdev-test: vq=");
    console_puts(ok_vq ? "ok" : "FAIL");
    console_puts(" rng=");
    console_puts(ok_rng ? "ok" : "FAIL");
    console_puts(" con=");
    console_puts(ok_con ? "ok" : "FAIL");
    console_puts(" vsock=");
    console_puts(ok_vsock ? "ok" : "FAIL");
    console_puts("\n");
}
