/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "io.h"
#include "ring.h"
#include "platform/platform.h"

#define ITS 0x8080000UL
#define RD PLAT_GICR_RD_BASE
#define TABLE __attribute__((aligned(65536)))
static u8 device[65536] TABLE, collection[65536] TABLE;
static u8 pending[65536] TABLE, property[65536] TABLE;
static u8 itt[2][4096] __attribute__((aligned(256)));
static u64 cmds[128][4] __attribute__((aligned(4096)));
static u32 tail;

#ifdef ESHINE_IO_WRAP
static u32 completed;
#endif

static void send(u64 op, u64 arg, u64 target)
{
    u32 next = its_next(tail);
    u32 index = tail / 32U;
    u64 reader = REG64(ITS + 0x90);
    REQUIRE(!its_full(tail, reader) && reader == tail);
    cmds[index][0] = op;
    cmds[index][1] = arg;
    cmds[index][2] = target;
    barrier_io();
    REG64(ITS + 0x88) = next;
    for (u32 n = 0; n < 1000000; n++) {
        reader = REG64(ITS + 0x90);
        enum io_progress state = io_progress(reader, tail, next);
        if (state == IO_ERROR)
            break;
        if (state == IO_DONE) {
            barrier_io();
            tail = next;
#ifdef ESHINE_IO_WRAP
            completed++;
#endif
            return;
        }
    }
    console_puthex(reader);
    io_fail("ITS command error or timeout", __LINE__);
}
void its_bind(u32 i, bool bind)
{
#ifdef ESHINE_IO_LINUX
    /* DeviceID and ITT follow the function. Event and LPI follow the slot. */
    u32 function = io_linux_device(i);
    u64 dev = SID(function) << 32;
    if (!bind)
        send(dev | 15, SPI(i), 0);
    send(dev | 8, 6, (u64)itt[function] | (bind ? VALID : 0));
    if (bind)
        send(dev | 10, (LPI(i) << 32) | SPI(i), 0);
#else
    u64 dev = SID(i) << 32;
    if (!bind)
        send(dev | 15, 0, 0);                           /* DISCARD */
    send(dev | 8, 0, (u64)itt[i] | (bind ? VALID : 0)); /* MAPD */
    if (bind)
        send(dev | 10, LPI(i) << 32, 0); /* MAPTI event 0 */
#endif
    send(5, 0, 0);                       /* SYNC redistributor 0 */
}
void its_init(void)
{
    REQUIRE(REG32(RD + 8) & 1);
    REQUIRE(REG64(ITS + 8) & 1);
    /* INTIDs 8192 and 8193, Group 1, priority 0x80, enabled. */
    property[0] = property[1] = 0x83;
    REG64(RD + 0x70) = (u64)property | 13;
    REG64(RD + 0x78) = (u64)pending;
    barrier_io();
    REG32(RD) = 1;
    REQUIRE(REG32(RD) & 1);
    /* Locate the device and collection tables by BASER type. */
    u32 found = 0;
    for (u32 i = 0; i < 8; i++) {
        u64 addr = ITS + 0x100 + i * 8;
        u32 type = (REG64(addr) >> 56) & 7;
        if (type != 1 && type != 4)
            continue;
        REG64(addr) = VALID | (2UL << 8) | (u64)(type == 1 ? device : collection);
        REQUIRE(REG64(addr) & VALID);
        found |= 1u << type;
    }
    REQUIRE(found == ((1u << 1) | (1u << 4)));
    REG64(ITS + 0x80) = VALID | (u64)cmds;
    REG32(ITS) = 1;
    send(9, 0, VALID); /* MAPC collection 0, CPU 0 */
}

#ifdef ESHINE_IO_WRAP
void its_wrap_check(void)
{
    REQUIRE(completed == 13 + 64 * 6 && tail == (completed * 32U & 4095U));
    REQUIRE(REG64(ITS + 0x90) == tail && REG64(ITS + 0x88) == tail);
    console_puts("ITS 397/397\n");
}
#endif
