// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 Julian Chu
/* Standalone Linux PID 1 for two QEMU PCIe controllers without disks. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <linux/vfio.h>
#include <poll.h>
#include <stdint.h>
#include <stdbool.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <unistd.h>

#define CHECK(expr)                                                                    \
    do {                                                                               \
        errno = 0;                                                                     \
        if (!(expr)) {                                                                 \
            fprintf(stderr, "FAIL line %d: %s%s%s\n", __LINE__, #expr,                 \
                    errno ? ": " : "", errno ? strerror(errno) : "");                  \
            reboot(RB_POWER_OFF);                                                      \
            _exit(1);                                                                  \
        }                                                                              \
    } while (0)

enum { PAGE = 4096, QUEUE = 0x100000, DATA = 0x200000, DEPTH = 16 };
struct controller {
    int container, irq;
    volatile uint32_t *bar;
    uint32_t *sq, *cq;
    char *data;
    unsigned tail;
};

static struct controller dev[2];

static void map(int fd, void *ptr, unsigned iova, unsigned size)
{
    struct vfio_iommu_type1_dma_map m = {
        .argsz = sizeof(m),
        .vaddr = (uintptr_t)ptr,
        .iova = iova,
        .size = size,
        .flags = VFIO_DMA_MAP_FLAG_READ | VFIO_DMA_MAP_FLAG_WRITE,
    };
    CHECK(ioctl(fd, VFIO_IOMMU_MAP_DMA, &m) == 0);
}

static void attach(struct controller *d, const char *bdf)
{
    char path[128], link[256] = {0};
    snprintf(path, sizeof(path), "/sys/bus/pci/devices/%s/iommu_group", bdf);
    CHECK(readlink(path, link, sizeof(link) - 1) > 0);
    CHECK(strrchr(link, '/'));
    snprintf(path, sizeof(path), "/dev/vfio/%s", strrchr(link, '/') + 1);
    printf("%s group %s\n", bdf, path);
    int group = open(path, O_RDWR);
    CHECK(group >= 0);
    d->container = open("/dev/vfio/vfio", O_RDWR);
    CHECK(d->container >= 0);
    CHECK(ioctl(group, VFIO_GROUP_SET_CONTAINER, &d->container) == 0);
    CHECK(ioctl(d->container, VFIO_SET_IOMMU, VFIO_TYPE1v2_IOMMU) == 0);
    int fd = ioctl(group, VFIO_GROUP_GET_DEVICE_FD, bdf);
    CHECK(fd >= 0);
    struct vfio_region_info region = {.argsz = sizeof(region),
                                      .index = VFIO_PCI_CONFIG_REGION_INDEX};
    CHECK(ioctl(fd, VFIO_DEVICE_GET_REGION_INFO, &region) == 0);
    uint16_t command = 6; /* Memory decoding and bus mastering */
    CHECK(pwrite(fd, &command, 2, region.offset + 4) == 2);
    region.index = VFIO_PCI_BAR0_REGION_INDEX;
    CHECK(ioctl(fd, VFIO_DEVICE_GET_REGION_INFO, &region) == 0);
    d->bar =
        mmap(NULL, 2 * PAGE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, region.offset);
    CHECK(d->bar != MAP_FAILED);
    d->irq = eventfd(0, EFD_NONBLOCK);
    CHECK(d->irq >= 0);
    struct {
        struct vfio_irq_set set;
        int event;
    } irq = {
        .set = {.argsz = sizeof(irq),
                .index = VFIO_PCI_MSIX_IRQ_INDEX,
                .flags = VFIO_IRQ_SET_DATA_EVENTFD | VFIO_IRQ_SET_ACTION_TRIGGER,
                .count = 1},
        .event = d->irq,
    };
    CHECK(ioctl(fd, VFIO_DEVICE_SET_IRQS, &irq) == 0);
    d->sq = aligned_alloc(PAGE, 4 * PAGE);
    CHECK(d->sq);
    d->cq = d->sq + PAGE / 4;
    d->data = (char *)d->sq + 3 * PAGE;
    map(d->container, d->sq, QUEUE, 3 * PAGE);
}

static void enable(struct controller *d)
{
    volatile uint32_t *r = d->bar;
    CHECK(!(r[0x1c / 4] & 1));
    memset(d->sq, 0, 2 * PAGE);
    d->tail = 0;
    r[0x24 / 4] = (DEPTH - 1) * 0x10001;
    r[0x28 / 4] = QUEUE;
    r[0x2c / 4] = 0;
    r[0x30 / 4] = QUEUE + PAGE;
    r[0x34 / 4] = 0;
    r[0x14 / 4] = 0x460001;
    CHECK(r[0x1c / 4] & 1);
}

static void identify(unsigned id, bool denied)
{
    struct controller *d = &dev[id];
    unsigned n = d->tail++;
    if (!denied)
        memset(d->data, 0, PAGE);
    CHECK(d->tail < DEPTH);
    uint32_t *sq = d->sq + n * 16;
    sq[0] = 6 | (n << 16); /* Identify Controller, CID = n */
    /* Limit a denied write to one dword. PRP2 is a private scratch page. */
    unsigned addr = denied ? DATA + PAGE - 4 : DATA;
    sq[6] = addr;
    if (denied)
        sq[8] = QUEUE + 2 * PAGE;
    sq[10] = 1;
    __sync_synchronize();
    d->bar[0x1000 / 4] = d->tail;
    struct pollfd fds[2] = {{dev[0].irq, POLLIN, 0}, {dev[1].irq, POLLIN, 0}};
    CHECK(poll(fds, 2, 3000) == 1);
    CHECK(fds[id].revents == POLLIN);
    eventfd_t count;
    CHECK(eventfd_read(d->irq, &count) == 0 && count == 1);
    __sync_synchronize();
    uint32_t status = d->cq[n * 4 + 3];
    printf("device %u IOVA %#x CQ %#x\n", id, addr, status);
    CHECK((status & 0x1ffff) == (0x10000 | n));
    CHECK((status >> 17) == (denied ? 4U : 0U)); /* Data Transfer Error */
    d->bar[0x1004 / 4] = d->tail;
    if (!denied)
        CHECK(!memcmp(d->data + 4, id ? "probeB" : "probeA", 6));
}

static void check_guard(const char *ptr)
{
    for (int i = 0; i < PAGE; i++)
        CHECK((unsigned char)ptr[i] == 0xa5);
}

int main(void)
{
    CHECK(mount("devtmpfs", "/dev", "devtmpfs", 0, NULL) == 0);
    int console = open("/dev/console", O_RDWR);
    CHECK(console >= 0);
    for (int i = 0; i < 3; ++i)
        CHECK(dup2(console, i) == i);
    setbuf(stdout, NULL);
    CHECK(mount("sysfs", "/sys", "sysfs", 0, NULL) == 0);
    CHECK(mount("proc", "/proc", "proc", 0, NULL) == 0);
    attach(&dev[0], "0000:00:02.0");
    attach(&dev[1], "0000:00:03.0");
    enable(&dev[0]);
    enable(&dev[1]);
    map(dev[0].container, dev[0].data, DATA, PAGE);
    identify(0, false);
    memset(dev[0].data, 0xa5, PAGE);
    identify(1, true); /* Only A owns DATA. */
    check_guard(dev[0].data);

    map(dev[1].container, dev[1].data, DATA, PAGE);
    identify(1, false);
    struct vfio_iommu_type1_dma_unmap drop = {
        .argsz = sizeof(drop),
        .iova = DATA,
        .size = PAGE,
    };
    CHECK(ioctl(dev[0].container, VFIO_IOMMU_UNMAP_DMA, &drop) == 0);
    CHECK(drop.size == PAGE);
    memset(dev[1].data, 0xa5, PAGE);
    identify(0, true); /* A's cached translation must no longer work. */
    check_guard(dev[0].data);
    check_guard(dev[1].data);

    dev[0].bar[0x14 / 4] = 0; /* Controller reset, not a PCI function reset. */
    CHECK(!(dev[0].bar[0x1c / 4] & 1));
    identify(1, false);
    enable(&dev[0]);
    map(dev[0].container, dev[0].data, DATA, PAGE);
    identify(0, false);
    CHECK(!memcmp(dev[1].data + 4, "probeB", 6));
    FILE *irqs = fopen("/proc/interrupts", "r");
    CHECK(irqs);
    char line[512];
    unsigned vectors = 0;
    while (fgets(line, sizeof(line), irqs)) {
        if (!strstr(line, "vfio-msix"))
            continue;
        fputs(line, stdout);
        CHECK(strstr(line, "ITS-MSI"));
        unsigned delivered;
        CHECK(sscanf(line, " %*u: %u", &delivered) == 1 && delivered == 3);
        vectors++;
    }
    CHECK(vectors == 2);
    puts("PASS SMMUv3/ITS");
    reboot(RB_POWER_OFF);
    return 1;
}
