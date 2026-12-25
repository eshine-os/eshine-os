/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "drivers/include/vgic.h"
#include "io.h"
#include "kernel/include/sched.h"
#include "kernel/include/vm_internal.h"
#include "reset.h"

#define BAR(i) (0x10000000UL + (i) * 0x100000UL)
#define CFG(i) (0x3f000000UL + (SID(i) << 12))
#define REG16(a) (*(volatile u16 *)(u64)(a))
_Static_assert(PLAT_VM1_RAM_SIZE == 0x40000000 && PLAT_VM2_RAM_SIZE == 0x40000000 &&
                   VM_RAM_IPA == 0x40000000,
               "unexpected DMA window");
static const u64 ram[] = {PLAT_VM1_RAM_PA, PLAT_VM2_RAM_PA};
static u32 probe[2][6], msix[2];

void io_fail(const char *why, u32 line)
{
    console_puts("IO FAIL ");
    console_puts(why);
    console_puthex(line);
    console_puts("\n");
    __asm__ volatile("mov x0,#8; movk x0,#0x8400,lsl #16; smc #0" ::: "x0", "memory");
    for (;;)
        __asm__ volatile("wfi");
}

void io_lpi(u64 id)
{
    REQUIRE(id == LPI(0) || id == LPI(1));
    u32 i = id - LPI(0);
    u32 spi = SPI(i);
    struct eshine_vm *vm = &vm_table[i + 1];

    vgic_dist_mmio_write(&vm->vgic, 0x200 + (spi / 32) * 4, 1U << (spi % 32), 4);
    for (u32 v = 0; v < 2; v++)
        if (vgic_spi_pending_for(&vm->vgic, v))
            sched_poke_cpu(vm_host_cpu(i + 1, v));
}

/* Expose one function at slot 1. BAR sizing must never move the physical
 * decoder, even transiently. Only Command and MSI-X control are writable. */
bool io_config(u32 i, u64 ipa, u64 iss, u64 *regs)
{
    u32 reg = (iss >> 16) & 31, size = 1U << ((iss >> 22) & 3);
    bool write = iss & 64;
    u32 val = reg == 31 ? 0 : regs[reg];
    u32 off = ipa & 4095;
    u64 cfg = CFG(i);
    if (size > 4 || (ipa & (size - 1)))
        return false;
    if ((ipa >> 12) == (MSI >> 12)) {
        val = 0; /* Virtual v2m IIDR. No guest CPU access to the ITS. */
    } else if ((ipa >> 20) != 0x3f0) {
        return false;
    } else if ((ipa >> 12) != 0x3f008) {
        val = ~0U;
    } else if (off >= 16 && off < 40) {
        u32 *bar = &probe[i][(off - 16) / 4];
        if (write && size == 4)
            __atomic_store_n(bar, val == ~0U, __ATOMIC_RELAXED);
        bool sizing = __atomic_load_n(bar, __ATOMIC_RELAXED);
        switch (off & ~3U) {
        case 16:
            val = sizing ? 0xffffc004 : BAR(0) | 4;
            break;
        case 32:
            val = sizing ? 0xffffe004 : (BAR(0) + 0x4000) | 4;
            break;
        case 20:
        case 36:
            val = sizing ? ~0U : 0;
            break;
        default:
            val = 0;
        }
        val >>= (off & 3) * 8;
    } else if (write) {
        if (off == 4 && size == 2)
            REG16(cfg + 4) = val & 0x406;
        if (off == msix[i] + 2 && size == 2)
            REG16(cfg + off) = val & 0xc000;
    } else {
        val = REG32(cfg + (off & ~3U)) >> ((off & 3) * 8);
    }
    if (!write && reg != 31)
        regs[reg] = val & ((1UL << (8 * size)) - 1);
    return true;
}

static void setup(u32 i)
{
    u64 cfg = CFG(i);
    REQUIRE(!(REG16(cfg + 4) & 6));
    msix[i] = capability(cfg, 0x11);
    REQUIRE(REG32(cfg + msix[i] + 4) == 4);
    REG32(cfg + 16) = BAR(i);
    REG32(cfg + 20) = 0;
    REG32(cfg + 32) = BAR(i) + 0x4000;
    REG32(cfg + 36) = 0;
    for (u32 j = 0; j < 6; j++)
        probe[i][j] = 0;
}

/* Issue a real Identify into the peer PA before either Linux starts.
 * Leave both private S2 roots installed for the native drivers. */
static void denied(u32 i)
{
    u64 b = BAR(i), cfg = CFG(i), base = ram[i] + 0x20000;
    u64 guard = ram[1 - i] + 0x30ffc;
    REG32(guard) = 0x55555555;
    for (u32 j = 0; j < 8192; j += 4)
        REG32(base + j) = 0;
    REG16(cfg + 4) = 0x406;
    REG32(b + 0x24) = 0x70007;
    REG64(b + 0x28) = 0x40020000;
    REG64(b + 0x30) = 0x40021000;
    REG32(b + 0x14) = 0x460001;
    for (u32 j = 0; j < 1000000 && !(REG32(b + 28) & 1); j++) {
    }
    REQUIRE(REG32(b + 28) & 1);
    REG32(base) = 6;
    REG64(base + 24) = guard;
    REG64(base + 32) = 0x40022000;
    REG32(base + 40) = 1;
    barrier_io();
    REG32(b + 4096) = 1;
    for (u32 j = 0; j < 1000000 && !REG32(base + 4108); j++) {
    }
    barrier_io();
    REQUIRE(REG32(base + 4108) == 0x90000 && REG32(guard) == 0x55555555);
    smmu_check(i, guard);
    REG32(b + 4100) = 1;
    REG32(b + 20) = 0;
    REG16(cfg + msix[i] + 2) = 0x8000;
    REG16(cfg + 4) = 0;
    REQUIRE(reset_function(cfg));
}

void io_linux_init(void)
{
    smmu_init();
    its_init();
    for (u32 i = 0; i < 2; i++) {
        smmu_bind(i, ram[i], true);
        setup(i);
        denied(i);
        its_bind(i, true);
    }
}

void io_linux_add(struct eshine_vm *vm)
{
    u32 i = vm->vmid - 1;
    REQUIRE(vm->n_dev < ESHINE_MAX_DEV);
    setup(i);
    vm->devices[vm->n_dev++] = (struct vm_device){BAR(0), BAR(i), 0x6000, S2_ATTR_DEVICE, 0};
}

/* This fixture exercises Linux's orderly shutdown only, with fixed ownership. */
void io_linux_stop(u32 i)
{
    u64 cfg = CFG(i);
    REG16(cfg + 4) = 0;
    REG16(cfg + msix[i] + 2) = 0x8000;
    REQUIRE(reset_function(cfg));
    smmu_check(i, 0);
    console_puts("IO FLR complete\n");
}
