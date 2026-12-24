/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "arch/arm64/include/mm.h"
#include "kernel/include/console.h"
#include "kernel/include/dtb.h"
#include "kernel/include/panic.h"
#include "kernel/include/util.h"
#include "kernel/include/vcpu.h"
#include "drivers/include/gicv3.h"
#include "drivers/include/timer.h"
#include "kernel/include/sched.h"
#include "kernel/include/vm.h"
#include "platform/platform.h"
#include "kernel/include/vm_internal.h"

struct vcpu *vm_vcpu_idx(u32 id, u32 vidx)
{
    if (id >= ESHINE_MAX_VMS || vidx >= vm_vcpu_count(id))
        return NULL;
    return &vm_table[id].vcpus[vidx];
}

struct vcpu *vm_vcpu(u32 id)
{
    return vm_vcpu_idx(id, 0);
}

struct eshine_vm *vm_of_vcpu(struct vcpu *v)
{
    u32 id;

    for (id = 0; id < ESHINE_MAX_VMS; id++) {
        u32 vi;

        for (vi = 0; vi < ESHINE_MAX_VCPUS; vi++)
            if (&vm_table[id].vcpus[vi] == v)
                return &vm_table[id];
    }
    panic("vm_of_vcpu: vcpu not in vm_table");
}

void vm_s2_ram_dump(u32 id)
{
    struct eshine_vm *vm = &vm_table[id];
    struct stage2_pool_info pool;
    enum vm_state state;
    u64 desc = 0ULL, vtcr = 0ULL;
    u32 ipa_bits = 0U, nr_tables = 0U;
    u64 flags;

    flags = vm_slot_lock(id);
    state = vm->state;
    if (state != VM_INIT && state != VM_DEAD) {
        desc = stage2_walk(&vm->space, vm->mem[0].ipa);
        ipa_bits = vm->space.ipa_bits;
        vtcr = vm->space.vtcr;
        nr_tables = vm->space.nr_tables;
    }
    stage2_pool_stats(&pool);
    vm_slot_unlock(id, flags);

    console_lock();
    vm_id_label(id);
    if (state == VM_INIT || state == VM_DEAD) {
        console_puts("no live stage-2 table\n");
    } else {
        console_puts("s2 ram l2=0x");
        console_puthex(desc);
        console_puts("\n  ipa=");
        util_putdec(ipa_bits);
        console_puts("b vtcr=0x");
        console_puthex(vtcr);
        console_puts(" tables=");
        util_putdec(nr_tables);
        console_puts(" pool=");
        util_putdec(pool.used);
        console_puts("/");
        util_putdec(pool.total);
        console_puts(" peak=");
        util_putdec(pool.peak);
        console_puts("\n");
    }
    console_unlock();
}

void vm_dbg_dump(void)
{
    u32 id, vi;

    for (id = 0; id < ESHINE_MAX_VMS; id++) {
        struct eshine_vm *vm = &vm_table[id];

        for (vi = 0; vi < ESHINE_MAX_VCPUS; vi++) {
            char c[3];

            c[0] = (char)('0' + id);
            c[1] = (char)('0' + vi);
            c[2] = '\0';
            console_puts("vm");
            console_putc(c[0]);
            console_puts(".v");
            console_putc(c[1]);
            console_puts(": mdscr=0x");
            console_puthex(vm->vcpus[vi].mdscr);
            console_puts("\n");
        }
    }
}

void vm_count_event(const struct vcpu *v, enum vm_event event)
{
    if ((u32)event >= VM_EVENT_COUNT)
        return;

    for (u32 id = 0; id < ESHINE_MAX_VMS; id++) {
        for (u32 vi = 0; vi < ESHINE_MAX_VCPUS; vi++) {
            if (v != &vm_table[id].vcpus[vi])
                continue;
            /* Only the active pump for this vCPU writes. Readers can
             * sample concurrently and generation changes require drain. */
            u64 *count = &vm_life[id].events[vi][event];
            u64 value = __atomic_load_n(count, __ATOMIC_RELAXED);

            __atomic_store_n(count, value + 1, __ATOMIC_RELAXED);
            return;
        }
    }
}

struct vm_info {
    enum vm_state state;
    u64 generation;
    u32 active;
    bool reserved;
    u32 n_vcpu;
    u32 cpu_map[ESHINE_MAX_VCPUS];
    u64 events[VM_EVENT_COUNT];
    u64 dma_rejects[VM_DMA_REJECT_COUNT];
};

static bool vm_info_snapshot(u32 id, struct vm_info *info)
{
    u64 flags;

    if (id >= ESHINE_MAX_VMS)
        return false;
    flags = vm_slot_lock(id);
    info->active = vm_life[id].active;
    info->reserved = vm_life[id].reserved;
    /* create_reserved can change state outside the slot lock. */
    info->state = info->reserved ? VM_STATE_MAX : vm_table[id].state;
    info->generation = vm_life[id].generation;
    info->n_vcpu = vm_vcpu_count(id);
    /* The lock pins the generation. Active vCPUs can still add events. */
    for (u32 event = 0; event < VM_EVENT_COUNT; event++) {
        u64 total = 0;

        for (u32 vi = 0; vi < info->n_vcpu; vi++)
            total += __atomic_load_n(&vm_life[id].events[vi][event],
                                     __ATOMIC_RELAXED);
        info->events[event] = total;
    }
    for (u32 why = 0; why < VM_DMA_REJECT_COUNT; why++) {
        u64 total = 0;

        for (u32 cpu = 0; cpu < VM_HOST_CPUS; cpu++)
            total += __atomic_load_n(&vm_life[id].dma_rejects[cpu][why],
                                     __ATOMIC_RELAXED);
        info->dma_rejects[why] = total;
    }
    vm_slot_unlock(id, flags);

    for (u32 vi = 0; vi < info->n_vcpu; vi++)
        info->cpu_map[vi] = vm_host_cpu(id, vi);
    return true;
}

/* Host inventory only. No guest mapping, BARs or physical devices. */
#define VPCI_SLOTS 4U

struct vpci_slot {
    bool assigned;
    u16 vendor, device;
};

static const struct vpci_slot vpci_slots[ESHINE_MAX_VMS][VPCI_SLOTS];

struct vpci_addr {
    u32 bus, device, function, reg;
};

/* A single logical bus, addressed relative to the start of its window. */
static bool vpci_decode(u64 offset, u32 width, struct vpci_addr *addr)
{
    if (offset >= (1ULL << 20))
        return false;
    addr->bus = offset >> 20;
    addr->device = (offset >> 15) & 31U;
    addr->function = (offset >> 12) & 7U;
    addr->reg = offset & 4095U;
    if (width != 1 && width != 2 && width != 4)
        return false;
    return addr->reg <= 4096U - width && !(addr->reg & (width - 1));
}

static bool vpci_read(u32 id, u64 offset, u32 width, u32 *value)
{
    struct vpci_addr addr;
    const struct vpci_slot *slot;
    u32 mask, identity;

    if (id >= ESHINE_MAX_VMS || !vpci_decode(offset, width, &addr))
        return false;
    mask = 0xffffffffU >> (32U - width * 8U);
    if (addr.bus || addr.function || addr.device >= VPCI_SLOTS ||
        !vpci_slots[id][addr.device].assigned) {
        *value = mask;
        return true;
    }
    slot = &vpci_slots[id][addr.device];
    identity = ((u32)slot->device << 16) | slot->vendor;
    *value = addr.reg < 4 ? (identity >> (8U * addr.reg)) & mask : 0;
    return true;
}

static void vpci_dump(u32 id)
{
    u32 count = 0;

    for (u32 dev = 0; dev < VPCI_SLOTS; dev++) {
        u32 identity;

        if (!vpci_read(id, dev << 15, 4, &identity) ||
            (identity & 0xffffU) == 0xffffU)
            continue;
        console_puts("\nvpci_dev");
        util_putdec(dev);
        console_puts(" device_vendor=0x");
        console_puthex(identity);
        count++;
    }
    console_puts("\nvpci_configured=");
    util_putdec(count);
}

bool vm_info_dump(u32 id)
{
    struct vm_info info;
    struct sched_frt_stat frt;

    if (!vm_info_snapshot(id, &info))
        return false;
    /* Sample accounting independently, after releasing the slot lock. */
    sched_frt_snapshot(id, 0, &frt);

    console_lock();
    vm_id_label(id);
    console_puts("state=");
    console_puts(info.reserved ? "busy" : vm_state_name(info.state));
    console_puts(" generation=0x");
    console_puthex(info.generation);
    console_puts(" active=0x");
    console_puthex(info.active);
    console_puts(" reserved=");
    util_putdec(info.reserved);
    for (u32 vi = 0; vi < info.n_vcpu; vi++) {
        console_puts(" vcpu");
        util_putdec(vi);
        console_puts("=pcpu");
        util_putdec(info.cpu_map[vi]);
    }
    console_puts("\nfrt: frame=0x");
    console_puthex(frt.frame_id);
    console_puts(" budget_cycles=0x");
    console_puthex(frt.budget_cycles);
    console_puts(" used_cycles=0x");
    console_puthex(frt.used_cycles);
    console_puts(" remaining_cycles=0x");
    console_puthex(frt.remaining_cycles);
    console_puts(" throttled_frame=");
    util_putdec(frt.throttled_frame);
    if (PLAT_PER_VCPU)
        console_puts(" vcpu=0");
    console_puts("\ntraps: hvc=0x");
    console_puthex(info.events[VM_TRAP_HVC]);
    console_puts(" mmio=0x");
    console_puthex(info.events[VM_TRAP_MMIO]);
    console_puts(" irq=0x");
    console_puthex(info.events[VM_TRAP_IRQ]);
    console_puts("\nexits: preempt=0x");
    console_puthex(info.events[VM_EXIT_PREEMPT]);
    console_puts(" yield=0x");
    console_puthex(info.events[VM_EXIT_YIELD]);
    console_puts(" reset=0x");
    console_puthex(info.events[VM_EXIT_RESET]);
    console_puts(" fault=0x");
    console_puthex(info.events[VM_EXIT_FAULT]);
    console_puts(" wait=0x");
    console_puthex(info.events[VM_EXIT_WAIT]);
    console_puts(" exit=0x");
    console_puthex(info.events[VM_EXIT_NORMAL]);
    console_puts("\nsoftware_dma_rejects: below_base=0x");
    console_puthex(info.dma_rejects[VM_DMA_BELOW_BASE]);
    console_puts(" too_long=0x");
    console_puthex(info.dma_rejects[VM_DMA_TOO_LONG]);
    console_puts(" past_end=0x");
    console_puthex(info.dma_rejects[VM_DMA_PAST_END]);
    vpci_dump(id);
    console_putc('\n');
    console_unlock();
    return true;
}

void vm_list(void)
{
    u32 i;

    console_puts("VM table:\n");
    for (i = 0; i < ESHINE_MAX_VMS; i++) {
        struct eshine_vm *vm = &vm_table[i];

        console_puts("  [");
        util_putdec(i);
        console_puts("] ");
        console_puts(vm_state_name(vm->state));
        if (vm->state != VM_INIT) {
            console_puts("  ram ");
            console_puthex(vm->mem[0].pa);
            console_puts("  entry ");
            console_puthex(vm->vcpus[0].pc);
        }
        console_putc('\n');
    }
}

void vm_rx_dump(void)
{
    static const char hex[] = "0123456789abcdef";
    u32 i, nr_lrs = gic_vif_lrs();

    console_puts("vmrx: owner=");
    if (sched_console_owner)
        console_puthex((u64)sched_console_owner);
    else
        console_puts("host");
    for (i = 0; i < nr_lrs; i++) {
        console_puts(" lr");
        util_putdec(i);
        console_puts("=");
        console_puthex(vgic_read_lr(i));
    }
    console_puts("\n");
    for (i = 0; i < ESHINE_MAX_VMS; i++) {
        struct eshine_vm *vm = &vm_table[i];
        u32 k = vm->vu.rx_t;

        if (vm->state == VM_INIT)
            continue;
        console_puts("  [");
        util_putdec(i);
        console_puts("] h=");
        util_putdec(vm->vu.rx_h);
        console_puts(" t=");
        util_putdec(vm->vu.rx_t);
        console_puts(" ris=");
        console_puthex(vm->vu.ris);
        console_puts(" imsc=");
        console_puthex(vm->vu.imsc);
        console_puts(" cr=");
        console_puthex(vm->vu.cr);
        console_puts(" rx:");
        while (k != vm->vu.rx_h) {
            u8 b = (u8)vm->vu.rx[k];

            console_putc(hex[(b >> 4) & 0xFu]);
            console_putc(hex[b & 0xFu]);
            console_putc(' ');
            k = (k + 1u) % VUART_RX_SIZE;
        }
        console_puts("\n");
    }
    {
        u64 sgi = gicr_for_cpu(0) + GICR_SGI_OFFSET;
#define RD32(a) (*(volatile u32 *)(a))

        {
            u64 vc, vv, vs;

            __asm__ volatile("mrs %0, cntv_ctl_el0" : "=r"(vc));
            __asm__ volatile("mrs %0, cntv_cval_el0" : "=r"(vv));
            __asm__ volatile("mrs %0, cntvct_el0" : "=r"(vs));
            console_puts("  cntv: ctl=");
            console_puthex(vc);
            console_puts(" cval=");
            console_puthex(vv);
            console_puts(" now=");
            console_puthex(vs);
            console_puts(" hpctl=");
            __asm__ volatile("mrs %0, cnthp_ctl_el2" : "=r"(vc));
            console_puthex(vc);
            console_puts(" hpcval=");
            __asm__ volatile("mrs %0, cnthp_cval_el2" : "=r"(vv));
            console_puthex(vv);
            console_puts(" hcr=");
            __asm__ volatile("mrs %0, ich_hcr_el2" : "=r"(vv));
            console_puthex(vv);
            console_puts(" vmcr=");
            __asm__ volatile("mrs %0, ich_vmcr_el2" : "=r"(vv));
            console_puthex(vv);
            console_puts("\n");
        }
        console_puts("  gicr0: pend=");
        console_puthex(RD32(sgi + 0x200));
        console_puts(" act=");
        console_puthex(RD32(sgi + 0x300));
        console_puts(" en=");
        console_puthex(RD32(sgi + 0x100));
        console_puts(" p26=");
        console_puthex(RD32(sgi + 0x418));
        console_puts(" p27=");
        console_puthex(RD32(sgi + 0x41c));
        console_puts("\n");
    }
}
