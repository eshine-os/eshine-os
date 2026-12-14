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

static struct eshine_vm vm_table[ESHINE_MAX_VMS];

/*
 * Apply ACL changes to inactive slots when rebuilding their stage-2 tables.
 */
static u8 xvm_acl[ESHINE_MAX_VMS] = { 1, 1, 0 };
static const struct mem_region xvm_window = {
    .ipa = PLAT_XVM_SHM_IPA,
    .pa = PLAT_XVM_SHM_PA,
    .size = PLAT_XVM_SHM_SIZE,
    .attr = S2_ATTR_NORMAL,
};

_Static_assert(PLAT_XVM_SHM_SIZE == 0x200000UL &&
               ((PLAT_XVM_SHM_PA | PLAT_XVM_SHM_IPA) & 0x1fffffUL) == 0,
               "XVM requires one aligned stage-2 block");
_Static_assert(PLAT_XVM_SHM_IPA >= PLAT_GUEST_RAM_IPA + PLAT_VM0_RAM_SIZE &&
               PLAT_XVM_SHM_IPA >= PLAT_GUEST_RAM_IPA + PLAT_VM1_RAM_SIZE &&
               PLAT_XVM_SHM_IPA <= PLAT_GUEST_RAM_IPA_END - PLAT_XVM_SHM_SIZE,
               "XVM must fit above both guests' private RAM");
_Static_assert(PLAT_XVM_SHM_PA >= PLAT_VM0_RAM_PA + PLAT_VM0_RAM_SIZE &&
               PLAT_XVM_SHM_PA >= PLAT_VM1_RAM_PA + PLAT_VM1_RAM_SIZE &&
               PLAT_XVM_SHM_PA <= PLAT_VM2_RAM_PA - PLAT_XVM_SHM_SIZE,
               "XVM must fit between private RAM slots");

/*
 * Admission and retirement use the same per-slot lock. No guest, device
 * cleanup or console output runs inside the critical section.
 */
#define HOST_KILL 6UL
static struct vm_lifetime {
    unsigned long lock;
    u32 active;
    bool reserved;
    u64 reason;
    u64 generation;
} life[ESHINE_MAX_VMS];

static u64 timer_generation[4];
/* Bound repeated wakes when a guest fails to rearm its timer. */
static u16 wake_retries[ESHINE_MAX_VMS * ESHINE_MAX_VCPUS];
static u64 wake_retries_cval[ESHINE_MAX_VMS * ESHINE_MAX_VCPUS];

u64 vm_slot_lock(u32 id)
{
    u64 flags, old;
    u32 failed;
    unsigned long *lock;

    if (id >= ESHINE_MAX_VMS)
        panic("invalid VM slot");
    lock = &life[id].lock;

    __asm__ volatile("mrs %0, daif\n\tmsr daifset, #2" : "=r"(flags) :: "memory");
    do {
        __asm__ volatile("ldaxr %0, [%1]" : "=r"(old) : "r"(lock) : "memory");
        if (old) {
            __asm__ volatile("yield");
            continue;
        }
        __asm__ volatile("stxr %w0, %2, [%1]" : "=&r"(failed)
                         : "r"(lock), "r"(1UL) : "memory");
        if (!failed)
            return flags;
    } while (1);
}

void vm_slot_unlock(u32 id, u64 flags)
{
    __asm__ volatile("stlr xzr, [%0]\n\tmsr daif, %1"
                     :: "r"(&life[id].lock), "r"(flags) : "memory");
}

static u64 vm_quanta[ESHINE_MAX_VMS];
static u64 vm_preempts[ESHINE_MAX_VMS];

u64 vm_quanta_of(u32 id)
{
    return id < ESHINE_MAX_VMS ? vm_quanta[id] : 0;
}

u64 vm_preempts_of(u32 id)
{
    return id < ESHINE_MAX_VMS ? vm_preempts[id] : 0;
}

void vm_preempt_tick(u32 id)
{
    if (id < ESHINE_MAX_VMS)
        vm_preempts[id]++;
}

#define VM_RAM_IPA    PLAT_GUEST_RAM_IPA
#define VM_UART_IPA   PLAT_GUEST_UART_IPA
#define VM_UART_SIZE  0x1000UL
#define VM_DTB_BUDGET 0x10000UL

struct vm_geometry {
    u64 ram_pa;
    u64 ram_size;
    u64 entry;
    u32 n_vcpu;
    u64 dtb_off;                   /* Offset into this VM's private RAM. */
    const unsigned char *dtb;
    const unsigned char *dtb_end;
};

static const struct vm_geometry vm_geo[ESHINE_MAX_VMS] = {
    [0] = { PLAT_VM0_RAM_PA, PLAT_VM0_RAM_SIZE, PLAT_GUEST_RAM_IPA, 2, 0xF00000UL,
            eshine_dtb, eshine_dtb_end },
    [1] = { PLAT_VM1_RAM_PA, PLAT_VM1_RAM_SIZE, PLAT_GUEST_RAM_IPA, 1, 0xF00000UL,
            eshine_dtb, eshine_dtb_end },
    [2] = { PLAT_VM2_RAM_PA, PLAT_VM2_RAM_SIZE, PLAT_GUEST_RAM_IPA + 0x80000UL, 2, 0x7F00000UL,
            eshine_linux_dtb, eshine_linux_dtb_end },
};

bool vm_guest_ram_contains(u64 pa, u64 len)
{
    for (u32 id = 0; id < ESHINE_MAX_VMS; id++) {
        const struct vm_geometry *geo = &vm_geo[id];
        u64 offset = pa - geo->ram_pa;
        if (pa >= geo->ram_pa && offset < geo->ram_size && len <= geo->ram_size - offset)
            return true;
    }
    return false;
}

u32 vm_cpu_map[ESHINE_MAX_VMS][ESHINE_MAX_VCPUS] = {
    {0, 3}, {0, 0}, {1, 2},
};

static bool vm_on_cpu(u32 id, u32 cpu)
{
    u32 vi;

    for (vi = 0; vi < ESHINE_MAX_VCPUS; vi++) {
        if (vm_cpu_map[id][vi] == cpu)
            return true;
    }
    return false;
}

static void vm_id_label(u32 id)
{
    console_puts("vm");
    util_putdec(id);
    console_puts(": ");
}

static const char *names[VM_STATE_MAX] = {
    [VM_INIT]      = "VM_INIT",
    [VM_CREATED]   = "VM_CREATED",
    [VM_RUNNING]   = "VM_RUNNING",
    [VM_PAUSED]    = "VM_PAUSED",
    [VM_TEARDOWN]  = "VM_TEARDOWN",
    [VM_DEAD]      = "VM_DEAD",
};

/* Reject state transitions absent from this table. */
static const bool allowed[VM_STATE_MAX][VM_STATE_MAX] = {
    [VM_INIT]     = { [VM_CREATED]  = true, },
    [VM_CREATED]  = { [VM_RUNNING]  = true, [VM_TEARDOWN] = true, },
    [VM_RUNNING]  = { [VM_PAUSED]   = true, [VM_TEARDOWN] = true, },
    [VM_PAUSED]   = { [VM_RUNNING]  = true, [VM_TEARDOWN] = true, },
    [VM_TEARDOWN] = { [VM_DEAD]     = true, },
    [VM_DEAD]     = { [VM_INIT]     = true, },
};

const char *vm_state_name(enum vm_state s)
{
    if (s >= VM_STATE_MAX)
        return "VM_?";
    return names[s];
}

bool vm_transition(struct eshine_vm *vm, enum vm_state next)
{
    if (next >= VM_STATE_MAX || !allowed[vm->state][next])
        panic("vm_transition: illegal state transition");
    vm->state = next;
    return true;
}

static int create_reserved(u32 id)
{
    struct eshine_vm *vm = &vm_table[id];

    if (vm->state == VM_DEAD)
        vm_transition(vm, VM_INIT);
    if (vm->state != VM_INIT) {
        console_lock();
        vm_id_label(id);
        console_puts("denied: slot busy\n");
        console_unlock();
        return -1;
    }

    virtio_net_reset(vm);
    vm->vmid = id;
    vm->n_mem = 1;
    vm->mem[0].ipa  = VM_RAM_IPA;
    vm->mem[0].pa   = vm_geo[id].ram_pa;
    vm->mem[0].size = vm_geo[id].ram_size;
    vm->mem[0].attr = S2_ATTR_NORMAL;
    if (id == 0 || id == 1) {
        vm->mem[1] = xvm_window;
        if (xvm_acl[id])
            vm->n_mem = 2;
    }
    vm->devices[0].ipa  = VM_UART_IPA;
    vm->devices[0].pa   = 0;
    vm->devices[0].size = VM_UART_SIZE;
    vm->devices[0].attr = S2_ATTR_EMULATED;
    vm->devices[0].dev  = VM_DEV_VUART;
    vm->devices[1].ipa  = VIRTIO_BASE;
    vm->devices[1].pa   = 0;
    vm->devices[1].size = 0x1000UL;
    vm->devices[1].attr = S2_ATTR_EMULATED;
    vm->devices[1].dev  = VM_DEV_VIRTIO;

    /*
     * VM2 uses the end of RAM, past the Linux Image and initramfs. The
     * bare-metal slots retain their existing DTB address.
     */
    {
        const unsigned char *blob = vm_geo[id].dtb;
        u64 dtb_size = (u64)(vm_geo[id].dtb_end - blob);
        u32 be32_0 = ((u32)blob[0] << 24) | ((u32)blob[1] << 16) |
                     ((u32)blob[2] << 8) | (u32)blob[3];
        u32 be32_4 = ((u32)blob[4] << 24) | ((u32)blob[5] << 16) |
                     ((u32)blob[6] << 8) | (u32)blob[7];
        if (be32_0 != 0xd00dfeedUL || be32_4 != dtb_size ||
            dtb_size > VM_DTB_BUDGET ||
            vm_geo[id].dtb_off > vm_geo[id].ram_size ||
            dtb_size > vm_geo[id].ram_size - vm_geo[id].dtb_off) {
            console_lock();
            vm_id_label(id);
            console_puts("dtb rejected (bad blob)\n");
            console_unlock();
            return -1;
        }
        memcpy((void *)(vm_geo[id].ram_pa + vm_geo[id].dtb_off), blob, dtb_size);
    }
    vuart_init(&vm->vu);
    memset(&vm->virtio, 0, sizeof(vm->virtio));
    vgic_reset(&vm->vgic, vm_geo[id].n_vcpu);

    vm->devices[2].ipa  = PLAT_GUEST_GICD_IPA;
    vm->devices[2].pa   = 0;
    vm->devices[2].size = 0x10000UL;
    vm->devices[2].attr = S2_ATTR_EMULATED;
    vm->devices[2].dev  = VM_DEV_VGICD;
    vm->devices[3].ipa  = PLAT_GUEST_GICR_IPA;
    vm->devices[3].pa   = 0;
    vm->devices[3].size = (vm_geo[id].n_vcpu > 1) ? 0x40000UL
                                    : 0x20000UL;
    vm->devices[3].attr = S2_ATTR_EMULATED;
    vm->devices[3].dev  = VM_DEV_VGICR;
    /*
     * Linux discovers the NIC from its DTB; VM0 probes the fixed MMIO address
     * on socket open. VM1 has no network device mapping.
     */
    vm->devices[4].ipa  = VIRTIO_NET_BASE;
    vm->devices[4].pa   = 0;
    vm->devices[4].size = 0x1000UL;
    vm->devices[4].attr = S2_ATTR_EMULATED;
    vm->devices[4].dev  = VM_DEV_VIRTIO_NET;
    vm->n_dev = id == 1 ? 4 : 5;
    {
        /* Secondary vCPUs wait for PSCI CPU_ON. */
        u32 nvc = vm_geo[id].n_vcpu;
        u32 vi;

        for (vi = 0; vi < nvc; vi++) {
            struct vcpu *v = &vm->vcpus[vi];

            /* Every previous writer has retired, including FPSIMD save. */
            memset(v, 0, sizeof(*v));
            wake_retries[id * ESHINE_MAX_VCPUS + vi] = 0;
            wake_retries_cval[id * ESHINE_MAX_VCPUS + vi] = 0;
            v->idx = vi;
            v->tpidr_el1 = vi;
            if (vi == 0) {
                v->pc = vm_geo[id].entry;
                v->sp = 0x40200000UL;
                v->pstate = 0x3C5UL;
                v->gprs[0] = VM_RAM_IPA + vm_geo[id].dtb_off;
            } else {
                v->pc = 0UL;
                v->sp = 0UL;
                v->pstate = 0UL;
                v->wait_state = 1UL;
            }
        }
    }

    if (stage2_build(&vm->space, vm->vmid, vm->mem, vm->n_mem,
                     vm->devices, vm->n_dev) != 0) {
        console_lock();
        vm_id_label(id);
        console_puts("stage2_build rejected config\n");
        console_unlock();
        return -1;
    }
    vm_transition(vm, VM_CREATED);
    console_lock();
    vm_id_label(id);
    console_puts("CREATED (ram ");
    console_puthex(vm->mem[0].pa);
    console_puts(", entry ");
    console_puthex(vm->vcpus[0].pc);
    console_puts(")\n");
    console_unlock();
    return 0;
}

static int start_reserved(u32 id)
{
    struct eshine_vm *vm;
    bool resumed;

    vm = &vm_table[id];
    resumed = (vm->state == VM_PAUSED);
    if (vm->state != VM_PAUSED && vm->state != VM_CREATED) {
        console_lock();
        vm_id_label(id);
        console_puts("denied: vmcreate first\n");
        console_unlock();
        return -1;
    }
    if (!resumed && id == 2) {
        u32 magic = *(volatile u32 *)(vm_geo[2].ram_pa +
                                      (vm_geo[2].entry - VM_RAM_IPA) + 0x38);
        if (magic != 0x644d5241u) {
            console_lock();
            vm_id_label(id);
            console_puts("denied: Linux Image not loaded at slot 2\n");
            console_puts("  bootstrap it: scripts/bootstrap.sh --fetch\n");
            console_puts("  (or --adopt --from ... ), then restart make run\n");
            console_unlock();
            return -1;
        }
    }
    if (!resumed && id != 1)
        virtio_net_attach(vm);
    if (!resumed) {
        /*
         * Reset stage-1 state at creation so later entries preserve guest
         * changes.
         */
        u64 sctlr;

        __asm__ volatile("mrs %0, sctlr_el1" : "=r"(sctlr));
        sctlr &= ~1UL;
        __asm__ volatile("msr sctlr_el1, %0" :: "r"(sctlr));
        vcpu_flush_all_tables();
    }
    console_lock();
    vm_id_label(id);
    if (resumed)
        console_puts("resumed (breakpoint)\n");
    else
        console_puts("entering EL1 via stage-2 (non-identity map)\n");
    console_unlock();
    return 0;
}

/*
 * Reserve across the entire automatic reset, including DEAD -> INIT. Publish
 * RUNNING only after device, frame and translation setup.
 */
static void publish_slot(u32 id, bool start)
{
    u64 flags = vm_slot_lock(id);

    if (start) {
        if (vm_table[id].state == VM_CREATED)
            life[id].generation++;
        vm_transition(&vm_table[id], VM_RUNNING);
    }
    life[id].reserved = false;
    vm_slot_unlock(id, flags);
    if (start)
        __asm__ volatile("dsb ishst\n\tsev" ::: "memory");
}

static int manage_slot(u32 id, bool start)
{
    u64 flags;
    int ret;

    if (id >= ESHINE_MAX_VMS) {
        console_puts("no such vm\n");
        return -1;
    }
    flags = vm_slot_lock(id);
    if (life[id].reserved || vm_table[id].state == VM_TEARDOWN ||
        vm_table[id].state == VM_RUNNING) {
        vm_slot_unlock(id, flags);
        vm_id_label(id);
        console_puts(start ? "denied: vmcreate first\n" : "denied: slot busy\n");
        return -1;
    }
    life[id].reserved = true;
    vm_slot_unlock(id, flags);
    ret = start ? start_reserved(id) : create_reserved(id);
    publish_slot(id, start && !ret);
    return ret;
}

int vm_create(u32 id) { return manage_slot(id, false); }
int vm_start(u32 id) { return manage_slot(id, true); }

/* Only the last departure, or the closer of an idle slot, gets here. */
static void finish_drain(u32 id, u64 reason)
{
    struct eshine_vm *vm = &vm_table[id];
    struct vcpu *owner = sched_console_owner;
    bool restart = false;
    u64 flags;

    vm->vu.flush_at = 0;
    vuart_tx_flush(&vm->vu, id);
    if (owner && vm_of_vcpu(owner) == vm) {
        sched_console_owner = NULL;
        if (reason == HOST_KILL)
            console_puts("console -> host\n");
    }
    if (reason != VCPU_YIELD)
        virtio_net_reset(vm);
    vcpu_flush_all_tables();
    flags = vm_slot_lock(id);
    if (reason != VCPU_YIELD)
        vm_transition(vm, VM_DEAD);
    life[id].reserved = reason == VCPU_RESET;
    vm_slot_unlock(id, flags);

    console_lock();
    vm_id_label(id);
    if (reason == HOST_KILL)
        console_puts("killed (host authority)\n");
    else if (reason == VCPU_YIELD)
        console_puts("yielded -> PAUSED (vmrun to resume)\n");
    else
        console_puts(reason == VCPU_FAULT ? "faulted -> VM_DEAD\n" : "VM_DEAD\n");
    console_unlock();
    if (reason == VCPU_RESET) {
        restart = !create_reserved(id) && !start_reserved(id);
        publish_slot(id, restart);
        if (!restart)
            console_puts("PSCI reset failed\n");
    }
}

struct vcpu *vm_vcpu_idx(u32 id, u32 vidx)
{
    if (id >= ESHINE_MAX_VMS || vidx >= ESHINE_MAX_VCPUS)
        return &vm_table[0].vcpus[0];
    return &vm_table[id].vcpus[vidx];
}

struct vcpu *vm_vcpu(u32 id)
{
    return &vm_table[id].vcpus[0];
}

u32 vm_vcpu_count(u32 id)
{
    return vm_geo[id].n_vcpu;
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

struct vcpu *vm_vtimer_runnable_owner(u32 cpu)
{
    u64 own = sched_vtimer_last[cpu];
    struct eshine_vm *vm;
    struct vcpu *v;

    /* Zero identifies VM0 vCPU0. Check the VM state to validate the owner. */
    if (cpu >= 4UL || (own >> 4) >= ESHINE_MAX_VMS)
        return NULL;
    vm = &vm_table[own >> 4];
    v = &vm->vcpus[own & 0xFUL];
    if (vm->state != VM_RUNNING || v->wait_state != 0UL ||
        timer_generation[cpu] != life[own >> 4].generation)
        return NULL;
    return v;
}

/*
 * Device DMA is confined to private RAM. The CPU-only XVM mapping may be
 * revoked while a device request is in flight.
 */
u64 vm_ipa_to_pa(const struct eshine_vm *vm, u64 ipa, u64 size)
{
    const struct mem_region *ram = &vm->mem[0];

    if (ipa < ram->ipa || size > ram->size || ipa - ram->ipa > ram->size - size)
        return 0;
    return ram->pa + (ipa - ram->ipa);
}

#define TRAIL_N 16384
struct trail_slot {
    u32 cpu;
    u32 ev;
    u64 a, b;
};
static struct trail_slot trail[TRAIL_N];
static volatile u32 trail_h;
static volatile unsigned long trail_lk;

/*
 * Mask IRQs before acquiring the lock. An interrupt on this CPU can also
 * append to the trace.
 */
static u64 trail_lock(void)
{
    u64 d;

    __asm__ volatile("mrs %0, daif" : "=r"(d));
    __asm__ volatile("msr daifset, #0xf" ::: "memory");
    for (;;) {
        unsigned long v, ok;

        __asm__ volatile("ldaxr %0, [%1]" : "=r"(v) : "r"(&trail_lk) : "memory");
        if (!v) {
            __asm__ volatile("stxr %w0, %2, [%1]"
                             : "=&r"(ok)
                             : "r"(&trail_lk), "r"(1UL) : "memory");
            if (!ok)
                return d;
        }
        __asm__ volatile("wfe");
    }
}

static void trail_unlock(u64 d)
{
    __asm__ volatile("stlr %0, [%1]" :: "r"(0UL), "r"(&trail_lk) : "memory");
    __asm__ volatile("sev");
    __asm__ volatile("msr daif, %0" :: "r"(d) : "memory");
}

void trail_add(u32 ev, u64 a, u64 b)
{
    struct trail_slot *s;
    u64 d;

    d = trail_lock();
    s = &trail[trail_h % TRAIL_N];
    trail_h++;
    s->cpu = cpu_id();
    s->ev = ev;
    s->a = a;
    s->b = b;
    trail_unlock(d);
}

void vm_trail_dump(u32 n, int cpu_f)
{
    u32 i, start, h;

    /* Snapshot the head so concurrent writers cannot extend the scan. */
    h = trail_h;
    console_lock();
    console_puts("vmtrail: h=");
    util_putdec(h);
    console_puts("\n");
    console_unlock();
    if (h > TRAIL_N)
        i = h - TRAIL_N;
    else
        i = 0;
    start = i;
    if (n && h - i > n)
        start = h - n;
    for (i = start; i < h; i++) {
        struct trail_slot *s = &trail[i % TRAIL_N];

        if (cpu_f >= 0 && s->cpu != (u32)cpu_f)
            continue;
        console_lock();
        console_puts("  #");
        util_putdec(i);
        console_puts(" cpu");
        util_putdec(s->cpu);
        console_puts(" ev");
        util_putdec(s->ev);
        console_puts(" a=");
        console_puthex(s->a);
        console_puts(" b=");
        console_puthex(s->b);
        console_puts("\n");
        console_unlock();
    }
}

u32 sched_vtimer_sweep(void)
{
    u64 now;
    u32 id, woke = 0;

    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(now));
    trail_add(12, now, woke);
    for (id = 0; id < ESHINE_MAX_VMS; id++) {
        u32 vi;

        u64 flags;

        if (!vm_on_cpu(id, cpu_id()))
            continue;
        flags = vm_slot_lock(id);
        if (vm_table[id].state != VM_RUNNING) {
            vm_slot_unlock(id, flags);
            continue;
        }
        for (vi = 0; vi < vm_vcpu_count(id); vi++) {
            struct vcpu *v = &vm_table[id].vcpus[vi];

            if (vm_cpu_map[id][vi] != cpu_id())
                continue;
            if (v->wait_state != 1UL || v->wait_reason != VCPU_WAIT_TIMER)
                continue;
            if (!(v->vtimer_ctl & 1UL) || v->vtimer_cval > now)
                continue;
            v->wait_state = 2UL;
            /*
             * Keep the saved timer enabled. The guest checks ISTATUS before
             * accepting the injected interrupt.
             */
            woke++;
            trail_add(2, ((u64)id << 4) | vi, now);
        }
        vm_slot_unlock(id, flags);
    }
    return woke;
}

static bool run_admitted(u32 id, u32 vi, u64 *result)
{
    struct eshine_vm *vm = &vm_table[id];
    struct vcpu *v = &vm->vcpus[vi];
    u64 reason;

    if (vm->state != VM_RUNNING)
        return false;
    if (v->wait_state == 1UL) {
        if (vgic_sgi_pending(&vm->vgic, vi) ||
            (vi == 0 && (v->wait_reason != VCPU_WAIT_TIMER ||
                         sched_console_owner == v ||
                         (vuart_rx_irq_ready(&vm->vu) &&
                          vgic_spi_enabled(&vm->vgic, GIC_SPI_UART))) &&
             ((vuart_rx_irq_ready(&vm->vu) &&
               vgic_spi_enabled(&vm->vgic, GIC_SPI_UART)) ||
              (virtio_irq_ready(vm) &&
               vgic_spi_enabled(&vm->vgic, GIC_SPI_VIRTIO)) ||
              (virtio_net_irq_ready(vm) &&
               vgic_spi_enabled(&vm->vgic, GIC_SPI_VNET)))))
            v->wait_state = 0UL;
        else if (v->wait_reason == VCPU_WAIT_TIMER &&
                 (v->vtimer_ctl & 1UL)) {
            u64 now_pump;

            __asm__ volatile("mrs %0, cntvct_el0" : "=r"(now_pump));
            if (v->vtimer_cval > now_pump)
                return false;
            u16 slot = (u16)(id * ESHINE_MAX_VCPUS + vi);

            if (wake_retries_cval[slot] != v->vtimer_cval) {
                wake_retries_cval[slot] = v->vtimer_cval;
                wake_retries[slot] = 0;
            }
            ++wake_retries[slot];
            if (wake_retries[slot] > 2000) {
                if (wake_retries[slot] == 2001) {
                    console_lock();
                    console_puts("CARM-STALL: vm=");
                    util_putdec(id);
                    console_puts(".");
                    util_putdec(vi);
                    console_puts(" cval frozen (consume-fail face)\n");
                    console_unlock();
                }
                return false;
            }
            v->wait_state = 2UL;
        }
        else {
            return false;
        }
    }
    trail_add(3, ((u64)id << 4) | vi,
              (v->wait_state << 8) | v->wait_reason);
    v->slice_left = SCHED_QUANTUM_TICKS;
    /*
     * Restore the virtual interface first so it cannot overwrite new
     * injections.
     */
    __asm__ volatile("msr ich_lr0_el2, %0" :: "r"(v->lr_vtimer));
    __asm__ volatile("msr ich_vmcr_el2, %0" :: "r"(v->vmcr));
    if (v->wait_state == 2UL) {
        if (v->wait_reason == VCPU_WAIT_TIMER) {
            if (vgic_ppi_enabled(&vm->vgic, GIC_PPI_VTIMER)) {
                vgic_inject_vtimer(vgic_ppi_prio(&vm->vgic,
                                                 GIC_PPI_VTIMER));
            }
            trail_add(5, v->vtimer_ctl, v->vtimer_cval);
        }
        v->wait_state = 0UL;
        v->wait_reason = 0UL;
    }
    if (vi < ESHINE_MAX_VCPUS) {
        u32 sintid;
        u8 sprio;

        if (vgic_sgi_take(&vm->vgic, vi, &sintid, &sprio)) {
            vgic_inject_sgi(sintid, sprio);
        }
    }
    if (vi == 0 && vuart_rx_irq_ready(&vm->vu) &&
        vgic_spi_enabled(&vm->vgic, GIC_SPI_UART)) {
        vgic_inject_uart();
        trail_add(4, (u64)vm->vu.rx_h, vm->vu.rx_t);
    }
    if (vi == 0 && virtio_irq_ready(vm) &&
        vgic_spi_enabled(&vm->vgic, GIC_SPI_VIRTIO)) {
        vgic_inject_virtio();
    }
    if (vi == 0 && virtio_net_irq_ready(vm) &&
        vgic_spi_enabled(&vm->vgic, GIC_SPI_VNET)) {
        vgic_inject_vnet();
    }
    /* Load the guest timer last to minimize the interval before entry. */
    __asm__ volatile("msr daifset, #2");
    __asm__ volatile("msr vmpidr_el2, %0" :: "r"(0x80000000UL | v->idx));
    fpsimd_load(v);
    __asm__ volatile("msr vbar_el1, %0" :: "r"(v->vbar));
    __asm__ volatile("msr cpacr_el1, %0" :: "r"(v->cpacr));
    __asm__ volatile("msr tcr_el1, %0" :: "r"(v->tcr));
    __asm__ volatile("msr ttbr0_el1, %0" :: "r"(v->ttbr0));
    __asm__ volatile("msr sctlr_el1, %0" :: "r"(v->sctlr));
    __asm__ volatile("msr cntv_cval_el0, %0" :: "r"(v->vtimer_cval));
    __asm__ volatile("msr cntv_ctl_el0, %0" :: "r"(v->vtimer_ctl));
    /*
     * Publish the timer owner only after loading this incarnation's hardware
     * timer, with IRQs still masked.
     */
    sched_vtimer_last[cpu_id()] = (id << 4) | vi;
    timer_generation[cpu_id()] = life[id].generation;
    reason = vcpu_run(v, vm->space.vttbr);
    vm_quanta[id]++;

    /* Mask IRQs before saving the timer so its state stays with this vCPU. */
    __asm__ volatile("msr daifset, #2");
    __asm__ volatile("mrs %0, cntv_ctl_el0" : "=r"(v->vtimer_ctl));
    __asm__ volatile("mrs %0, cntv_cval_el0" : "=r"(v->vtimer_cval));
    __asm__ volatile("mrs %0, sctlr_el1" : "=r"(v->sctlr));
    __asm__ volatile("mrs %0, ttbr0_el1" : "=r"(v->ttbr0));
    __asm__ volatile("mrs %0, tcr_el1" : "=r"(v->tcr));
    __asm__ volatile("mrs %0, vbar_el1" : "=r"(v->vbar));
    __asm__ volatile("mrs %0, cpacr_el1" : "=r"(v->cpacr));
    __asm__ volatile("mrs %0, ich_lr0_el2" : "=r"(v->lr_vtimer));
    __asm__ volatile("mrs %0, ich_vmcr_el2" : "=r"(v->vmcr));
    fpsimd_save(v);
    __asm__ volatile("msr daifclr, #2");
    cur_vcpu = NULL;
    if (reason == VCPU_PREEMPT) {
        sched_preempts++;
        vm_preempt_tick(id);
    } else if (reason == VCPU_WAIT) {
        v->pc += 4;
        v->wait_state = 1UL;
        v->wait_reason = (v->vtimer_ctl & 1UL) ? VCPU_WAIT_TIMER
                                               : VCPU_WAIT_RX;
        trail_add(1, v->wait_reason, v->vtimer_cval);
        /*
         * Pair with the producer barrier in shell.c. Recheck only deliverable
         * interrupts to avoid spinning on masked RX data.
         */
        if (sched_console_owner == v) {
            __asm__ volatile("dmb ish");
            if (vuart_rx_irq_ready(&vm->vu) &&
                vgic_spi_enabled(&vm->vgic, GIC_SPI_UART)) {
                v->wait_state = 0UL;
                trail_add(16, ((u64)id << 4) | vi, v->wait_reason);
            }
        }
        (void)0;
    } else {
        *result = reason;
    }
    return true;
}

static bool pump_run_vcpu(u32 id, u32 vi)
{
    struct eshine_vm *vm = &vm_table[id];
    struct vm_lifetime *l = &life[id];
    u64 flags, reason = VCPU_PREEMPT;
    bool ran, finish;

    if (vm->state != VM_RUNNING)
        return false;
    flags = vm_slot_lock(id);
    if (vm->state != VM_RUNNING || l->reserved || (l->active & (1U << vi))) {
        vm_slot_unlock(id, flags);
        return false;
    }
    /* vm_cpu_map pins each vCPU to exactly one non-reentrant pump. */
    l->active |= 1U << vi;
    vm_slot_unlock(id, flags);

    ran = run_admitted(id, vi, &reason);

    flags = vm_slot_lock(id);
    if (reason != VCPU_PREEMPT && vm->state == VM_RUNNING) {
        l->reason = reason;
        l->reserved = true;
        vm_transition(vm, reason == VCPU_YIELD ? VM_PAUSED : VM_TEARDOWN);
    }
    /* Terminal or reset exits from a peer override a cooperative pause. */
    if ((reason == VCPU_FAULT || reason == VCPU_EXIT ||
         reason == VCPU_RESET) && vm->state == VM_PAUSED) {
        l->reason = reason;
        vm_transition(vm, VM_TEARDOWN);
    }
    l->active &= ~(1U << vi);
    finish = !l->active && l->reserved;
    reason = l->reason;
    vm_slot_unlock(id, flags);
    if (finish)
        finish_drain(id, reason);
    return ran;
}

static bool vm_all_parked(struct eshine_vm *vm)
{
    u32 vn = vm_vcpu_count(vm->vmid);
    u32 vi;

    for (vi = 0; vi < vn; vi++) {
        if (vm->vcpus[vi].wait_state != 1UL)
            return false;
    }
    return true;
}

bool sched_pump(void)
{
    static u32 rr_next;
    bool progressed = false;
    u32 n;

    {
        u64 now;

        __asm__ volatile("mrs %0, cntpct_el0" : "=r"(now));
        for (n = 0; n < ESHINE_MAX_VMS; n++) {
            struct eshine_vm *fvm = &vm_table[n];

            if (fvm->state != VM_RUNNING)
                continue;
            if (fvm->vu.flush_at && (long long)(now - fvm->vu.flush_at) >= 0) {
                console_lock();
                if (vm_all_parked(fvm) && !vuart_rx_has_data(&fvm->vu)) {
                    fvm->vu.flush_at = 0;
                    console_unlock();
                    vuart_tx_flush(&fvm->vu, n);
                } else {
                    console_unlock();
                }
            }
        }
    }

    if (sched_vtimer_recall[cpu_id()]) {
        u32 last = (u32)sched_vtimer_last[cpu_id()];
        u32 lid = last >> 4, lvi = last & 0xF;
        bool stale = true;

        sched_vtimer_recall[cpu_id()] = 0UL;
        if (lid < ESHINE_MAX_VMS) {
            u64 flags = vm_slot_lock(lid);

            stale = vm_table[lid].state != VM_RUNNING ||
                    timer_generation[cpu_id()] != life[lid].generation ||
                    vm_cpu_map[lid][lvi] != cpu_id();
            vm_slot_unlock(lid, flags);
        }
        if (stale)
            vgic_wake_waiter();
        else
            rr_next = lid;
    }
    for (n = 0; n < ESHINE_MAX_VMS; n++) {
        u32 id = (rr_next + n) % ESHINE_MAX_VMS;
        struct eshine_vm *vm = &vm_table[id];

        if (!vm_on_cpu(id, cpu_id()))
            continue;
        if (sched_console_owner &&
            vm_of_vcpu(sched_console_owner) != vm)
            continue;
        {
            u32 vi;

            for (vi = 0; vi < vm_vcpu_count(id); vi++) {
                if (vm_cpu_map[id][vi] != cpu_id())
                    continue;
                if (pump_run_vcpu(id, vi)) {
                    rr_next = (id + 1) % ESHINE_MAX_VMS;
                    progressed = true;
                }
            }
        }
    }
    return progressed;
}

void hv_sp_el1_tramp_hit(struct vcpu *v, u64 val, u64 tag)
{
    console_puts("[SP_EL1-TRAMP] cpu=");
    util_putdec(cpu_id());
    console_puts(" vcpu=");
    util_putdec(v->idx);
    console_puts(" val=");
    console_puthex(val);
    console_puts(" tag=");
    console_puthex(tag);
    console_puts("\n");
}

void pump_cpu(u32 cpu)
{
    for (;;) {
        u32 id, vi;
        bool ran = false;

        for (id = 0; id < ESHINE_MAX_VMS; id++) {
            if (vm_table[id].state != VM_RUNNING)
                continue;
            for (vi = 0; vi < vm_vcpu_count(id); vi++) {
                if (vm_cpu_map[id][vi] != cpu)
                    continue;
                if (pump_run_vcpu(id, vi))
                    ran = true;
            }
        }
        if (!ran)
            __asm__ volatile("wfe");
    }
}

int vm_kill(u32 id)
{
    struct eshine_vm *vm;
    u64 flags;
    bool idle;

    if (id >= ESHINE_MAX_VMS) {
        console_puts("no such vm\n");
        return -1;
    }
    vm = &vm_table[id];
    flags = vm_slot_lock(id);
    if (life[id].reserved || (vm->state != VM_CREATED &&
        vm->state != VM_PAUSED && vm->state != VM_RUNNING)) {
        vm_slot_unlock(id, flags);
        vm_id_label(id);
        console_puts("kill denied (dead or never created)\n");
        return -1;
    }
    vm_transition(vm, VM_TEARDOWN);
    life[id].reserved = true;
    life[id].reason = HOST_KILL;
    idle = !life[id].active;
    vm_slot_unlock(id, flags);
    if (idle) {
        finish_drain(id, HOST_KILL);
    } else {
        u64 start, freq, now;

        /* Wake sleeping pumps and wait briefly for remote vCPUs to drain. */
        __asm__ volatile("dsb ishst\n\tsev" ::: "memory");
        __asm__ volatile("mrs %0, cntpct_el0" : "=r"(start));
        __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
        while (__atomic_load_n(&life[id].reserved, __ATOMIC_ACQUIRE) &&
               vm->state == VM_TEARDOWN) {
            __asm__ volatile("mrs %0, cntpct_el0" : "=r"(now));
            if (freq && (now - start) >= freq + freq / 2UL) {
                console_lock();
                vm_id_label(id);
                console_puts("teardown pending (remote vCPU busy)\n");
                console_unlock();
                break;
            }
            __asm__ volatile("yield");
        }
    }
    return 0;
}

int vm_net_configure(bool enabled)
{
    enum vm_state rt_state, linux_state;
    int ret = -1;
    u64 f0 = vm_slot_lock(0);
    u64 f2 = vm_slot_lock(2);

    rt_state = vm_table[0].state;
    linux_state = vm_table[2].state;
    if (!life[0].reserved && !life[2].reserved &&
        (rt_state == VM_INIT || rt_state == VM_DEAD) &&
        (linux_state == VM_INIT || linux_state == VM_DEAD)) {
        virtio_net_set_link(enabled);
        ret = 0;
    }
    vm_slot_unlock(2, f2);
    vm_slot_unlock(0, f0);
    return ret;
}

int vm_xvm_acl(u32 id, u32 on)
{
    struct eshine_vm *vm;
    int had, now;
    u64 flags;

    if (id >= ESHINE_MAX_VMS || (id != 0 && id != 1))
        return -1;
    vm = &vm_table[id];
    flags = vm_slot_lock(id);
    if (life[id].reserved) {
        vm_slot_unlock(id, flags);
        return -1;
    }
    had = xvm_acl[id];
    now = on ? 1 : 0;
    if (had != now && vm->state != VM_INIT && vm->state != VM_DEAD) {
        if (stage2_window_toggle(&vm->space, &vm->mem[1], now) < 0) {
            vm_slot_unlock(id, flags);
            return -1;
        }
        vm->n_mem = now ? 2 : 1;
    }
    xvm_acl[id] = (u8)now;
    vm_slot_unlock(id, flags);
    return 0;
}

void vm_s2_ram_dump(u32 id)
{
    const struct eshine_vm *vm = &vm_table[id];

    console_lock();
    vm_id_label(id);
    if (vm->state == VM_INIT || vm->state == VM_DEAD) {
        console_puts("no live stage-2 table\n");
    } else {
        console_puts("s2 ram l2=0x");
        console_puthex(vm->space.l2_ram[0]);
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
    u32 i;
    u64 lr0, lr1, lr2, lr3;

    __asm__ volatile("mrs %0, ich_lr0_el2" : "=r"(lr0));
    __asm__ volatile("mrs %0, ich_lr1_el2" : "=r"(lr1));
    __asm__ volatile("mrs %0, ich_lr2_el2" : "=r"(lr2));
    __asm__ volatile("mrs %0, ich_lr3_el2" : "=r"(lr3));
    console_puts("vmrx: owner=");
    if (sched_console_owner)
        console_puthex((u64)sched_console_owner);
    else
        console_puts("host");
    console_puts(" lr0=");
    console_puthex(lr0);
    console_puts(" lr1=");
    console_puthex(lr1);
    console_puts(" lr2=");
    console_puthex(lr2);
    console_puts(" lr3=");
    console_puthex(lr3);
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

void vm_state_demo(void)
{
    static struct eshine_vm demo;
    static const enum vm_state path[] = {
        VM_CREATED, VM_RUNNING, VM_PAUSED, VM_RUNNING, VM_TEARDOWN, VM_DEAD,
    };
    u32 i;

    demo.state = VM_INIT;
    console_puts("VM state machine (lifecycle first):\n");
    console_puts("  VM_INIT -> VM_CREATED -> VM_RUNNING <-> VM_PAUSED\n");
    console_puts("  VM_RUNNING/VM_PAUSED -> VM_TEARDOWN -> VM_DEAD\n");
    console_puts("  any other transition: panic (default-deny)\n");

    console_puts("demo walk:");
    for (i = 0; i < sizeof(path) / sizeof(path[0]); i++) {
        vm_transition(&demo, path[i]);
        console_puts(" ");
        console_puts(vm_state_name(demo.state));
    }
    console_puts("\n");
}
