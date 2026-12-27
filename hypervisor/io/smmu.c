/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "io.h"
#include "ring.h"
#include "arch/arm64/include/mm.h"

#define SMMU 0x9050000UL
#define S32(off) REG32(SMMU + (off))
#define S64(off) REG64(SMMU + (off))
#define ALIGNED __attribute__((aligned(4096)))
static u64 streams[32][8] ALIGNED;
static u64 commands[64][2] ALIGNED;
static volatile u64 events[64][4] ALIGNED;
static struct vm_space dma[2];
static u32 prod, cons;

#ifdef ESHINE_IO_WRAP
static u32 completed;
#endif

static void command(u64 op, u64 arg)
{
    u32 next = smmu_next(prod);
    u32 index = prod & 63U;
    u64 reader = S32(0x9c);
    REQUIRE(!smmu_full(prod, reader) && reader == prod);
    commands[index][0] = op;
    commands[index][1] = arg;
    barrier_io();
    S32(0x98) = next;
    for (u32 n = 0; n < 1000000; n++) {
        reader = S32(0x9c);
        enum io_progress state = io_progress(reader, prod, next);
        if (state == IO_ERROR)
            break;
        if (state == IO_DONE) {
            barrier_io();
            REQUIRE(S32(0x60) == S32(0x64));
            prod = next;
#ifdef ESHINE_IO_WRAP
            completed++;
#endif
            return;
        }
    }
    console_puthex(reader);
    io_fail("SMMU command error or timeout", __LINE__);
}

void smmu_init(void)
{
    REQUIRE(S32(0) & 1); /* S2P */
    REQUIRE(!S32(0x24));
    S64(0x80) = (u64)streams;
    S32(0x88) = 5; /* linear, 32 SIDs */
    S64(0x90) = (u64)commands | 6;
    S64(0xa0) = (u64)events | 6;
    barrier_io();
    S32(0x20) = 0xd; /* command and event queues, translation */
    REQUIRE(S32(0x24) == 0xd);
}

/* Only change STEs while the guest is stopped and all commands completed.
 * Drain the old translations before releasing their backing tables. */
static void invalidate(u32 i)
{
    command(3 | (SID(i) << 32), 1);          /* CFGI_STE, leaf */
    command(0x28 | ((u64)(i + 1) << 32), 0); /* TLBI_S12_VMALL */
    command(0x46, 0);                        /* CMD_SYNC */
}
void smmu_detach(u32 i)
{
    streams[SID(i)][0] = 0;
    invalidate(i);
    stage2_destroy(&dma[i]);
}
void smmu_bind(u32 i, u64 ram, bool data)
{
#ifdef ESHINE_IO_LINUX
    (void)data;
    struct mem_region private = {0x40000000, ram, 0x40000000, S2_ATTR_NORMAL};
    struct vm_device doorbell = {MSI & ~4095UL, MSI & ~4095UL, 4096, S2_ATTR_DEVICE, 0};
#else
    /* Never share the CPU root. The SID can reach only its three queue/
     * scratch pages, the ITS doorbell page and an optional data page. */
    struct vm_device pages[] = {
        {QUEUE, ram + 0x10000, 0x3000, S2_ATTR_NORMAL, 0},
        {MSI & ~4095UL, MSI & ~4095UL, 4096, S2_ATTR_DEVICE, 0},
        {DATA(i), ram + 0x20000, 4096, S2_ATTR_NORMAL, 0},
    };
#endif
    struct vm_space *s = &dma[i];
    u64 *ste = streams[SID(i)];
    REQUIRE(!ste[0]);
#ifdef ESHINE_IO_LINUX
    REQUIRE(!stage2_build_ipa(s, i, 32, &private, 1, &doorbell, 1));
#else
    REQUIRE(!stage2_build_ipa(s, i, 32, 0, 0, pages, data ? 3 : 2));
#endif
    /* S2VMID, VTCR fields, AArch64 tables and recorded faults. */
    ste[2] = (i + 1) | ((s->vtcr & 0x7ffff) << 32) | (1UL << 51) | (1UL << 58);
    ste[3] = (u64)s->pgd;
    barrier_io();
    ste[0] = 13; /* valid, stage 2 only */
    invalidate(i);
}
void smmu_check(u32 i, u64 fault)
{
    /* No outstanding global error, no unexpected events or overflow. */
    REQUIRE(S32(0x60) == S32(0x64));
    REQUIRE(S32(0x100a8) == (fault ? smmu_next(cons) : cons));
    if (!fault)
        return;
    barrier_io();
    REQUIRE((events[cons & 63U][0] & 255) == 0x10);
    REQUIRE((events[cons & 63U][0] >> 32) == SID(i));
    REQUIRE(events[cons & 63U][2] == fault);
    console_puts("SMMU fault SID/IOVA ");
    console_puthex(SID(i));
    console_puts("/");
    console_puthex(fault);
    console_puts("\n");
    barrier_io();
    cons = smmu_next(cons);
    S32(0x100ac) = cons;
}

#ifdef ESHINE_IO_LINUX
/* Under cmd_lock. A peer's translation fault belongs to its physical
 * function, even when the other slot is the first one to retire. */
void smmu_collect(void)
{
    REQUIRE(S32(0x60) == S32(0x64));
    u32 end = S32(0x100a8);
    REQUIRE(end < 128 && ((end - cons) & 127U) <= 64);
    barrier_io();
    while (cons != end) {
        volatile u64 *event = events[cons & 63U];
        u64 sid = event[0] >> 32;
        REQUIRE((event[0] & 255) == 0x10 && (sid == SID(0) || sid == SID(1)));
        io_linux_fault(sid == SID(1), event[2]);
        barrier_io();
        cons = smmu_next(cons);
        S32(0x100ac) = cons;
    }
}
#endif

#ifdef ESHINE_IO_WRAP
void smmu_wrap_check(void)
{
    REQUIRE(completed == 18 + 64 * 6 && prod == (completed & 127U));
    REQUIRE(S32(0x9c) == prod && S32(0x98) == prod);
    REQUIRE(cons == 67 && S32(0x100a8) == cons && S32(0x100ac) == cons);
    console_puts("CMDQ 402/402 EVTQ 67/67\n");
}
#endif
