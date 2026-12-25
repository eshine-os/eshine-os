/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "io.h"
#include "kernel/include/vm_internal.h"
#include "drivers/include/gicv3.h"

#define BAR(i) (0x10000000UL + (i) * 0x100000UL)
#define CFG(i) (0x3f000000UL + (SID(i) << 12))
#define SPI(i) (80 + (i))
static const u64 ram[] = {PLAT_VM1_RAM_PA, PLAT_VM2_RAM_PA};
static volatile u32 irqs[2];
static volatile bool assigned[2];
static u32 tail[2];

static void poweroff(void) __attribute__((noreturn));
static void poweroff(void)
{
    __asm__ volatile("mov x0,#8; movk x0,#0x8400,lsl #16; smc #0" ::: "x0", "memory");
    for (;;)
        __asm__ volatile("wfi");
}
void io_fail(const char *why, u32 line)
{
    console_puts("IO FAIL ");
    console_puts(why);
    console_puthex(line);
    console_puts("\n");
    poweroff();
}

void io_lpi(u64 id)
{
    REQUIRE(id == LPI(0) || id == LPI(1));
    u32 i = id - LPI(0);
    REQUIRE(assigned[i]);
    irqs[i]++;
    vgic_vcpu_inject_spi(&vm_table[i + 1].vcpus[0], SPI(i), 0x80);
}

static u32 capability(u64 cfg, u32 id)
{
    u32 cap = REG32(cfg + 0x34) & 255;
    for (u32 n = 0; n < 48 && cap >= 64 && cap <= 0xf4 && !(cap & 3); n++) {
        u32 header = REG32(cfg + cap);
        if ((header & 255) == id)
            return cap;
        cap = (header >> 8) & 255;
    }
    io_fail("missing PCI capability", __LINE__);
}

/* QEMU fixture only. Both queues are drained and the old domain is
 * detached. Keep MSI-X enabled as an observable reset witness. */
static bool reset_function(u64 cfg)
{
    u64 express = cfg + capability(cfg, 0x10);
    u64 msix = cfg + capability(cfg, 0x11);
    volatile u16 *control = (volatile u16 *)(express + 8);
    u32 identity = REG32(cfg);
    if (!(REG32(express + 4) & (1u << 28)) || (REG32(cfg + 4) & 6) ||
        !(REG32(msix) & (1u << 31)))
        return false;
    for (u32 n = 0; n < 100000; n++) {
        if (REG32(express + 8) & (1u << 21))
            continue; /* Transactions Pending */
        *control |= 0x8000;
        barrier_io();
        for (u32 j = 0; j < 100000; j++) {
            if (REG32(cfg) == identity && !(REG32(cfg + 4) & 6) &&
                !(*control & 0x8000) && !(REG32(msix) & (1u << 31)))
                return true;
        }
        return false;
    }
    return false;
}

/* A synthetic configuration space never acknowledges a reset write. */
static void check_reset_failures(void)
{
    static volatile u32 config[64];
    u64 cfg = (u64)config;
    REG32(cfg + 0x34) = 0x40;
    REG32(cfg + 0x40) = 0x8010;
    REG32(cfg + 0x80) = (1u << 31) | 0x11;
    REQUIRE(!reset_function(cfg)); /* FLR unsupported */
    REQUIRE(!REG32(cfg + 0x48));
    REG32(cfg + 0x44) = 1u << 28;
    REG32(cfg + 0x48) = 1u << 21;
    REQUIRE(!reset_function(cfg)); /* pending transactions */
    REQUIRE(REG32(cfg + 0x48) == (1u << 21));
    REG32(cfg + 0x48) = 0;
    REQUIRE(!reset_function(cfg)); /* reset never completed */
    REQUIRE(REG32(cfg + 0x48) == 0x8000);
    console_puts("EL2 FLR rejection checks passed\n");
}

static void attach(u32 i)
{
    struct eshine_vm *vm = &vm_table[i + 1];
    struct vm_device pages[] = {
        {BAR(i), BAR(i), 8192, S2_ATTR_DEVICE, 0},
        {0x40000000, ram[i], 4096, S2_ATTR_NORMAL, 0},
        {0x4000e000, ram[i] + 0xe000, 4096, S2_ATTR_NORMAL, 0},
        {0x40010000, ram[i] + 0x10000, 0x3000, S2_ATTR_NORMAL, 0},
        {0x40020000, ram[i] + 0x20000, 4096, S2_ATTR_NORMAL, 0},
    };
    REQUIRE(!(REG32(CFG(i) + 4) & 6));
    vm->vmid = i + 1;
    REQUIRE(!stage2_build(&vm->space, i + 1, NULL, 0, pages, sizeof(pages) / sizeof(pages[0])));
    /* The private root has never been installed. Only the single code
     * page at L1[1]/L2[0]/L3[0] changes from RW+XN to RO+X. */
    const u64 mask = 0x0000fffffffff000ULL;
    REQUIRE((vm->space.pgd[1] & 3) == 3);
    u64 *l2 = (u64 *)(vm->space.pgd[1] & mask);
    REQUIRE((l2[0] & 3) == 3);
    u64 *l3 = (u64 *)(l2[0] & mask);
    REQUIRE((stage2_walk(&vm->space, 0x40000000) & (mask | 3)) == (ram[i] | 3));
    l3[0] &= ~((3UL << 53) | (1UL << 7));
    vcpu_flush_tables(vm->space.vttbr);
    REQUIRE(!stage2_walk(&vm->space, BAR(1 - i)));
    REQUIRE(!stage2_walk(&vm->space, BAR(i) + 0x10000));
    REQUIRE(!stage2_walk(&vm->space, CFG(i)));
    REQUIRE(!stage2_walk(&vm->space, MSI));
    REQUIRE(!stage2_walk(&vm->space, 0x9050000));
    vm_transition(vm, VM_CREATED);
    vm->vcpus[0].vmcr = (255UL << 24) | ICH_VMCR_VENG1;
    smmu_bind(i, ram[i], true);
    its_bind(i, true);

    u64 cfg = CFG(i), msix = BAR(i) + 0x10000;
    REQUIRE(REG32(cfg + 8) >> 8 == 0x010802);
    u32 cap = capability(cfg, 0x11);
    REQUIRE(REG32(cfg + cap + 4) == 4); /* exclusive BAR4 */
    REG32(cfg + 16) = BAR(i);
    REG32(cfg + 20) = 0;
    REG32(cfg + 32) = msix;
    REG32(cfg + 36) = 0;
    REG32(cfg + 4) = 2;
    REG32(msix) = MSI;
    REG32(msix + 4) = 0;
    REG32(msix + 8) = 0;
    REG32(msix + 12) = 0;
    REG32(cfg + cap) |= 1u << 31;
    barrier_io();
    assigned[i] = true;
    REG32(cfg + 4) = 6;
    vm_transition(vm, VM_RUNNING);
}

static void enter(u32 i, u64 addr, u32 expected, u32 irq)
{
    struct eshine_vm *vm = &vm_table[i + 1];
    struct vcpu *v = &vm->vcpus[0];
    v->pc = 0x40000000;
    v->pstate = 0x3c5;
    v->sp = 0x4000f000;
    v->gprs[0] = BAR(i);
    v->gprs[1] = tail[i];
    v->gprs[2] = addr;
    v->gprs[3] = !addr;
    __asm__ volatile("msr daifset,#2" ::: "memory");
    cur_vcpu = v;
    vgic_vcpu_load(v);
    /* A timer tick may preempt even the first instruction. Resume the
     * saved PC and registers, never resubmit a doorbell. */
    u64 result;
    do {
        v->slice_left = 1;
        result = vcpu_run(v, vm->space.vttbr, vm->space.vtcr);
    } while (result == VCPU_PREEMPT && vm->state == VM_RUNNING);
    if (result != VCPU_YIELD) {
        console_puthex(result);
        console_puthex(v->pc);
        console_puthex(irqs[i]);
        io_fail("guest exit", __LINE__);
    }
    __asm__ volatile("msr daifset,#2" ::: "memory");
    vgic_vcpu_save(v);
    cur_vcpu = NULL;
    REQUIRE(v->gprs[0] == expected);
    if (!addr)
        REQUIRE(v->gprs[1] == irq);
}

static void identify(u32 i, u64 denied)
{
    /* A denied PRP1 covers just the last dword. PRP2 points to private
     * scratch. Expect NVMe Data Transfer Error and an intact target. */
    u64 target = denied ? denied : DATA(i);
    u32 before = irqs[i], other = irqs[1 - i];
    u64 guard = ram[denied == DATA(1 - i) ? 1 - i : i] + 0x20000;
    for (u32 j = 0; j < 4096; j += 4)
        REG32(guard + j) = 0x55555555;
    barrier_io();
    enter(i, target + (denied ? 4092 : 0), tail[i] | (denied ? 0x90000 : 0x10000), 1023);
    tail[i]++;
    __asm__ volatile("msr daifclr,#2; isb" ::: "memory");
    for (u32 n = 0; n < 1000000 && irqs[i] == before; n++)
        __asm__ volatile("yield");
    REQUIRE(irqs[i] == before + 1 && irqs[1 - i] == other);
    /* Inspect the peer first, consume the owner SPI once, then check
     * that no second interrupt is pending. 1023 means spurious. */
    if (vm_table[2 - i].state == VM_RUNNING)
        enter(1 - i, 0, 0, 1023);
    enter(i, 0, 0, SPI(i));
    enter(i, 0, 0, 1023);
    smmu_check(i, denied ? target + 4092 : 0);
    if (denied) {
        for (u32 j = 0; j < 4096; j += 4)
            REQUIRE(REG32(guard + j) == 0x55555555);
    } else {
        /* Identify Controller serial at byte 4: probeA or probeB. */
        REQUIRE(REG32(guard + 4) == 0x626f7270);
        REQUIRE((REG32(guard + 8) & 65535) == (0x4165 + i * 256));
    }
    console_puts("VM/virtual SPI ");
    console_puthex(i + 1);
    console_puts("/");
    console_puthex(SPI(i));
    console_puts("\n");
}

void io_test(void)
{
    /* Fixed fixture: one boot CPU, one vCPU per VM, no concurrent pump. */
    console_puts("EL2 IO start\n");
    check_reset_failures();
    smmu_init();
    its_init();
    attach(0);
    attach(1);
    identify(0, 0);
    identify(1, 0);
    identify(1, DATA(0));
    identify(0, DATA(1));

    /* Both admin queues are drained. Freeze A while removing its data
     * page, then issue another Identify through the retained queue. */
    REG32(CFG(0) + 4) = 2;
    REQUIRE(!(REG32(CFG(0) + 4) & 4));
    smmu_detach(0);
    smmu_bind(0, ram[0], false);
    REG32(CFG(0) + 4) = 6;
    identify(0, DATA(0));

    /* Reclaim A completely before running B. No stale LPI may arrive
     * during that interval or be delivered to the new generation. */
    REG32(BAR(0) + 20) = 0;
    REQUIRE(!(REG32(BAR(0) + 28) & 1));
    REG32(CFG(0) + 4) = 0;
    REQUIRE(!(REG32(CFG(0) + 4) & 6));
    assigned[0] = false;
    its_bind(0, false);
    smmu_detach(0);
    struct eshine_vm *vm = &vm_table[1];
    vm_transition(vm, VM_TEARDOWN);
    vcpu_flush_tables(vm->space.vttbr);
    stage2_destroy(&vm->space);
    vm_transition(vm, VM_DEAD);
    REQUIRE(!stage2_walk(&vm->space, BAR(0)));
    REQUIRE(reset_function(CFG(0)));
    console_puts("EL2 FLR complete A\n");
    identify(1, 0);
    vm_transition(vm, VM_INIT);
    for (u32 j = 0; j < 0x3000; j += 4)
        REG32(ram[0] + 0x10000 + j) = 0;
    tail[0] = 0;
    attach(0);
    enter(0, 0, 0, 1023);
    identify(0, 0);
    REQUIRE(irqs[0] == 4 && irqs[1] == 3);
    console_puts("EL2 IO PASS\n");
    poweroff();
}
