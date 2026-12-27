/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "drivers/include/vgic.h"
#include "io.h"
#include "kernel/include/spinlock.h"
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
static u64 cmd_lock, route_lock[2];
static bool live[2];
static u32 swapped;
static bool shared_failed, initialized;
static enum io_stop_result first[2]; /* physical function, under cmd_lock */
static u32 frozen[2]; /* slot, published to remote vmkill */

bool io_linux_frozen(u32 slot)
{
    return __atomic_load_n(&frozen[slot], __ATOMIC_ACQUIRE) != 0;
}

void io_linux_fault(u32 function, u64 iova)
{
    if (!first[function]) {
        first[function] = IO_DMA_FAULT;
        console_puts("IO translation fault SID/IOVA ");
        console_puthex(SID(function));
        console_puts("/");
        console_puthex(iova);
        console_puts("\n");
    }
}

/* Slot reservations pin this permutation through teardown. VM_DEAD is
 * published only after FLR, ITS/SMMU detach and CPU Stage-2 destruction. */
bool io_linux_swap(void)
{
    u64 first = vm_slot_lock(1);
    u64 second = vm_slot_lock(2);
    bool ready = !__atomic_load_n(&shared_failed, __ATOMIC_ACQUIRE) &&
                 vm_table[1].state == VM_DEAD && !vm_life[1].reserved &&
                 vm_table[2].state == VM_DEAD && !vm_life[2].reserved;

    if (ready)
        swapped ^= 1U;
    vm_slot_unlock(2, second);
    vm_slot_unlock(1, first);
    return ready;
}

u32 io_linux_device(u32 slot)
{
    return slot ^ swapped;
}

static u32 probe[2][6], msix[2];

void io_fail(const char *why, u32 line)
{
    /* Freestanding EL2 cannot call the compiler's outline atomic helpers. */
    static u64 failure_lock;
    u64 flags = el2_spin_acquire(&failure_lock, true, false);
    bool already_failed = __atomic_load_n(&shared_failed, __ATOMIC_RELAXED);
    __atomic_store_n(&shared_failed, true, __ATOMIC_RELEASE);
    el2_spin_release(&failure_lock, flags, false);
    if (already_failed)
        for (;;)
            __asm__ volatile("wfi");
    console_puts(initialized ? "IO FAIL shared isolation unknown, shutdown " :
                               "IO FAIL startup self-test, shutdown ");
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

    u64 flags = el2_spin_acquire(&route_lock[i], true, false);
    if (!live[i]) {
        el2_spin_release(&route_lock[i], flags, false);
        return;
    }
    vgic_dist_mmio_write(&vm->vgic, 0x200 + (spi / 32) * 4, 1U << (spi % 32), 4);
    for (u32 v = 0; v < 2; v++)
        if (vgic_spi_pending_for(&vm->vgic, v))
            sched_poke_cpu(vm_host_cpu(i + 1, v));
    el2_spin_release(&route_lock[i], flags, false);
}

/* Expose one function at slot 1. BAR sizing must never move the physical
 * decoder, even transiently. Only Command and MSI-X control are writable. */
bool io_config(u32 i, u64 ipa, u64 iss, u64 *regs)
{
    i = io_linux_device(i);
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
    REQUIRE(msix[i]);
    REQUIRE(REG32(cfg + msix[i] + 4) == 4);
    REG32(cfg + 16) = BAR(i);
    REG32(cfg + 20) = 0;
    REG32(cfg + 32) = BAR(i) + 0x4000;
    REG32(cfg + 36) = 0;
    for (u32 j = 0; j < 6; j++)
        probe[i][j] = 0;
}

/* Issue a real Identify into the peer PA before either Linux starts.
 * Release the probe mappings before creating the guests. */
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
        smmu_detach(i);
    }
    initialized = true;
}

void io_linux_add(struct eshine_vm *vm)
{
    u32 i = io_linux_device(vm->vmid - 1);
    REQUIRE(vm->n_dev < ESHINE_MAX_DEV);
    setup(i);
    vm->devices[vm->n_dev++] = (struct vm_device){BAR(0), BAR(i), 0x6000, S2_ATTR_DEVICE, 0};
}

/* Serialize the shared command queues, never the NVMe drain. */
void io_linux_start(u32 slot)
{
    u32 i = io_linux_device(slot);
    u64 flags = el2_spin_acquire(&cmd_lock, true, false);
    REQUIRE(!__atomic_load_n(&shared_failed, __ATOMIC_ACQUIRE));
    smmu_bind(i, ram[slot], true);
    its_bind(slot, true);
    el2_spin_release(&cmd_lock, flags, false);

    flags = el2_spin_acquire(&route_lock[slot], true, false);
    live[slot] = true;
    el2_spin_release(&route_lock[slot], flags, false);
}

/* Last vCPU out. QEMU drains block requests on CC.EN clear. Keep DMA
 * translations and the old guest's memory pinned until RDY clears. */
enum io_stop_result io_linux_stop(u32 slot)
{
    u32 i = io_linux_device(slot);
    u64 cfg = CFG(i), b = BAR(i);
    u64 flags = el2_spin_acquire(&route_lock[slot], true, false);
    live[slot] = false;
    el2_spin_release(&route_lock[slot], flags, false);

    enum io_stop_result cleanup = IO_STOPPED;
    REG16(cfg + msix[i] + 2) = 0xc000; /* MSI-X enabled, function masked */
    barrier_io();
    /* A guest may have disabled BAR decoding without stopping NVMe.
     * Restore only decoding, preserving the bus-master bit until drain. */
    if (!(REG16(cfg + 4) & 2)) {
        REG16(cfg + 4) |= 2;
        barrier_io();
    }
    if (!(REG16(cfg + 4) & 2) || !(REG16(cfg + msix[i] + 2) & 0x4000)) {
        cleanup = IO_DRAIN_FAILED;
    } else {
        REG32(b + 0x14) = 0;
        barrier_io();
        for (u32 n = 0; n < 1000000 && (REG32(b + 0x1c) & 1); n++) {
        }
        if (REG32(b + 0x1c) & 1)
            cleanup = IO_DRAIN_FAILED;
    }
    REG16(cfg + 4) = 0;
    barrier_io();
    if (!cleanup && !reset_function(cfg))
        cleanup = IO_FLR_FAILED;

    flags = el2_spin_acquire(&cmd_lock, true, false);
    REQUIRE(!__atomic_load_n(&shared_failed, __ATOMIC_ACQUIRE));
    smmu_collect();
    if (!first[i])
        first[i] = cleanup;
    enum io_stop_result result = first[i];
    if (!result) {
        its_bind(slot, false);
        smmu_detach(i);
    }
    el2_spin_release(&cmd_lock, flags, false);
    if (result) {
        console_lock();
        console_puts("IO frozen slot/SID ");
        console_puthex(slot + 1);
        console_puts("/");
        console_puthex(SID(i));
        console_puts(result == IO_DMA_FAULT ? " translation fault" :
                     result == IO_DRAIN_FAILED ? " drain failed" : " FLR failed");
        if (cleanup && result != cleanup)
            console_puts(cleanup == IO_DRAIN_FAILED ? " cleanup: drain failed" :
                                                      " cleanup: FLR failed");
        console_puts("; pinned RAM, CPU/DMA tables, ITS and NVMe\n");
        console_unlock();
        __atomic_store_n(&frozen[slot], result, __ATOMIC_RELEASE);
        return result;
    }
    console_puts("IO FLR complete\n");
    return IO_STOPPED;
}
