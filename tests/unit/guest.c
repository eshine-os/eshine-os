/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include "utest.h"
#include <string.h>

/* Replace only MMIO. Exercise the same queue, parser and output code as EL1. */
#define GUEST_MMIO_H
static unsigned int regs[64], sent;

static unsigned int mmio_read32(unsigned long addr)
{
    return regs[(addr & 255) / 4];
}

static void mmio_write32(unsigned long addr, unsigned int value)
{
    if (addr == 0x09000000UL)
        sent++;
    else
        regs[(addr & 255) / 4] = value;
}

#include "fdt.h"
#include "../../guest/drivers/virtio_blk.c"

static int response;
static unsigned completed;

int guest_blk_wait(const volatile unsigned int *done, u64 timeout)
{
    CHECK(timeout == 50 && !*done);
    if (response < 0)
        return 0;
    g_stat = response;
    memset(bounce, 'B', sizeof(bounce));
    g_used->e[g_used->idx & VRING_MASK].len = completed;
    g_used->idx++;
    regs[VR_INT_STATUS / 4] = 1;
    virtio_isr();
    return *done;
}

static void block_test(void)
{
    char data[512] = "original";

    CHECK(!virtio_blk_init());
    CHECK(virtio_blk_rw(0, 7, data, 50) < 0);
    regs[VR_MAGIC / 4] = VIRTIO_MAGIC;
    regs[VR_VERSION / 4] = VIRTIO_VERSION;
    regs[VR_DEVICE_ID / 4] = VIRTIO_DEVID_BLK;
    CHECK(virtio_blk_init());
    regs[VR_MAGIC / 4] = 0;
    CHECK(!virtio_blk_init());
    CHECK(virtio_blk_rw(0, 7, data, 50) == -1);
    regs[VR_MAGIC / 4] = VIRTIO_MAGIC;
    CHECK(virtio_blk_init());
    completed = 1;
    response = 1;
    CHECK(virtio_blk_rw(1, 7, data, 50) == 1);
    CHECK(virtio_blk_rw(0, 7, data, 50) == 1);
    CHECK(!strcmp(data, "original"));
    response = 0;
    completed = 512; /* A complete read also returns a status byte. */
    CHECK(virtio_blk_rw(0, 7, data, 50) == -3);
    CHECK(!strcmp(data, "original"));
    CHECK(virtio_blk_rw(0, 7, data, 50) == -1);
    CHECK(virtio_blk_init());
    completed = 1;
    CHECK(!virtio_blk_rw(1, 7, data, 50));
    completed = 513;
    CHECK(!virtio_blk_rw(0, 7, data, 50));
    CHECK(data[511] == 'B');
    uart_putn(data, sizeof(data));
    CHECK(sent == 512);
    uart_putn(data, 64);
    CHECK(sent == 576);
    response = -1;
    CHECK(virtio_blk_rw(0, 7, data, 50) == -2);
    memset(bounce, 'L', sizeof(bounce));
    virtio_isr();
    CHECK(data[0] == 'B' && virtio_blk_rw(0, 7, data, 50) == -1);
}

static void dtb_test(void)
{
    unsigned char blob[88] = {
        [3] = 0xed, [7] = 88, [11] = 40, [15] = 76, [23] = 17,
        [35] = 11, [39] = 36, [43] = 1, [51] = 1, [52] = 'n',
        [59] = 3, [63] = 4, [68] = 'o', [69] = 'k', [75] = 9,
    };
    const unsigned char *node;

    blob[0] = 0xd0;
    blob[1] = 0x0d;
    blob[2] = 0xfe;
    memcpy(blob + 76, "compatible", 11);
    CHECK(!fdt_init(blob, 39) && !fdt_init(blob, 87));
    blob[39] = 40;
    CHECK(!fdt_init(blob, sizeof(blob)));
    blob[39] = 36;
    CHECK(fdt_init(blob, sizeof(blob)));
    node = fdt_find("/n");
    CHECK(node && !strcmp(fdt_prop_str(node, "compatible"), "ok"));
    blob[67] = 11;
    CHECK(!fdt_prop_str(node, "compatible"));
    blob[67] = 0;
    blob[86] = 'X';
    CHECK(!fdt_prop_str(node, "compatible"));
    blob[86] = 0;
    blob[60] = 255;
    CHECK(!fdt_prop_str(node, "compatible"));
    blob[60] = 0;
    memset(blob + 68, 'A', 4);
    CHECK(!fdt_prop_str(node, "compatible"));
    memset(blob + 52, 'A', 24);
    CHECK(!fdt_find("/n"));
}

int main(void)
{
    (void)fdt_check;
    dtb_test();
    block_test();
    return 0;
}
