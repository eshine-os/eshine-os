/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "kernel/include/spinlock.h"
#include "kernel/include/err_handler.h"
#ifdef ESHINE_IO_LINUX
#include "io/io.h"
#endif
#include "arch/arm64/include/mm.h"
#include "kernel/include/console.h"
#include "kernel/include/obs.h"
#include "kernel/include/dtb.h"
#include "kernel/include/panic.h"
#include "kernel/include/resource_policy.h"
#include "kernel/include/util.h"
#include "kernel/include/vcpu.h"
#include "drivers/include/gicv3.h"
#include "drivers/include/timer.h"
#include "drivers/include/vwdg.h"
#include "kernel/include/sched.h"
#include "kernel/include/vm.h"
#include "platform/platform.h"
#include "kernel/include/vm_internal.h"

struct eshine_vm vm_table[ESHINE_MAX_VMS];

/*
 * Admission and retirement use the same per-slot lock. No guest, device
 * cleanup or console output runs inside the critical section.
 */
struct vm_lifetime vm_life[ESHINE_MAX_VMS];

u64 vm_slot_lock(u32 id)
{
    if (id >= ESHINE_MAX_VMS)
        panic("invalid VM slot");
    return el2_spin_acquire(&vm_life[id].lock, true, false);
}

void vm_slot_unlock(u32 id, u64 flags)
{
    el2_spin_release(&vm_life[id].lock, flags, false);
}

void vm_id_label(u32 id)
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

void vm_transition(struct eshine_vm *vm, enum vm_state next)
{
    if ((u32)vm->state >= VM_STATE_MAX || (u32)next >= VM_STATE_MAX ||
        !allowed[vm->state][next])
        panic("vm_transition: illegal state transition");
    vm->state = next;
}

/* Only active guest dispatch or the reserved slot owner may sample this.
 * Neither can overlap publication of another generation. */
u64 vm_device_generation(const struct eshine_vm *vm)
{
    if (!vm || vm->vmid >= ESHINE_MAX_VMS || vm != &vm_table[vm->vmid])
        return 0;
    return vm_life[vm->vmid].generation;
}

static void vm_reset_virtio_devices(struct eshine_vm *vm)
{
    virtio_net_reset(vm);
    virtio_rng_reset(vm);
    virtio_con_reset(vm);
    virtio_vsock_reset(vm);
}

static int create_reserved(u32 id)
{
    struct eshine_vm *vm = &vm_table[id];

    u64 flags = vm_slot_lock(id);

    if (!vm_life[id].reserved)
        panic("VM creation without reservation");
    if (vm->state == VM_DEAD)
        vm_transition(vm, VM_INIT);
    bool ready = vm->state == VM_INIT;

    vm_slot_unlock(id, flags);
    if (!ready) {
        console_lock();
        vm_id_label(id);
        console_puts("denied: slot busy\n");
        console_unlock();
        return -1;
    }

    vm->vmid = id;
    if (!vm_resource_policy_check(id)) {
        console_lock();
        vm_id_label(id);
        console_puts("denied: resource policy check failed\n");
        console_unlock();
        return -1;
    }
    vm_reset_virtio_devices(vm);
    sched_frt_reset_vm(id);
    vm->n_mem = 1;
    vm->mem[0].ipa  = VM_RAM_IPA;
    vm->mem[0].pa   = vm_descs[id].ram_pa;
    vm->mem[0].size = vm_descs[id].ram_size;
    vm->mem[0].attr = S2_ATTR_NORMAL;
    if (!vm_dma_plan_valid(vm)) {
        console_puts("denied: invalid DMA policy\n");
        return -1;
    }
    if (vm_descs[id].xvm_eligible) {
        vm->mem[1] = vm_xvm_window;
        if (vm_xvm_acl_flags[id])
            vm->n_mem = 2;
    }
    /* Generic VM descriptors only support emulated devices. The QEMU
     * Linux passthrough path manages its own SMMU and ITS bindings.
     */
    for (u32 i = 0; i < vm_descs[id].n_mmio; i++) {
        if (vm_descs[id].mmio[i].attr != S2_ATTR_EMULATED) {
            console_puts("denied: device passthrough unavailable\n");
            return -1;
        }
    }
    vm->n_dev = vm_descs[id].n_mmio;
    memcpy(vm->devices, vm_descs[id].mmio,
           vm->n_dev * sizeof(vm->devices[0]));

    {
        const unsigned char *blob = vm_descs[id].dtb;
        u64 dtb_size = (u64)(vm_descs[id].dtb_end - blob);
        if (dtb_size < 8UL) {
            console_puts("dtb rejected (short header)\n");
            return -1;
        }
        u32 be32_0 = ((u32)blob[0] << 24) | ((u32)blob[1] << 16) |
                     ((u32)blob[2] << 8) | (u32)blob[3];
        u32 be32_4 = ((u32)blob[4] << 24) | ((u32)blob[5] << 16) |
                     ((u32)blob[6] << 8) | (u32)blob[7];
        if (be32_0 != 0xd00dfeedUL || be32_4 != dtb_size ||
            dtb_size > VM_DTB_BUDGET ||
            vm_descs[id].dtb_off > vm_descs[id].ram_size ||
            dtb_size > vm_descs[id].ram_size - vm_descs[id].dtb_off) {
            console_lock();
            vm_id_label(id);
            console_puts("dtb rejected (bad blob)\n");
            console_unlock();
            return -1;
        }
        memcpy((void *)(vm_descs[id].ram_pa + vm_descs[id].dtb_off), blob, dtb_size);
        if (dtb_size < VM_DTB_BUDGET)
            memset((void *)(vm_descs[id].ram_pa + vm_descs[id].dtb_off + dtb_size),
                   0, VM_DTB_BUDGET - dtb_size);
    }
#if PLAT_LINUX_SOURCE
    /* Linux reclaims its initrd and modifies its Image. Restore each generation
     * from the loader reservation, never from the other running guest. */
    if (vm_is_linux(id)) {
        const u64 *src = (const u64 *)(PLAT_LINUX_SOURCE + (id - 1) * PLAT_LINUX_BYTES);
        u64 *dst = (u64 *)vm_descs[id].ram_pa;

        for (u64 i = 0; i < PLAT_LINUX_BYTES / sizeof(*dst); i++)
            dst[i] = src[i];

        /* Publish the restored Image, initrd and DTB before EL1 starts MMU-off. */
        u64 ctr, base = vm_descs[id].ram_pa;
        __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
        u64 line = 4UL << ((ctr >> 16) & 15);
        for (u64 off = 0; off < PLAT_LINUX_BYTES; off += line)
            __asm__ volatile("dc cvac, %0" :: "r"(base + off) : "memory");
        for (u64 off = 0; off < VM_DTB_BUDGET; off += line)
            __asm__ volatile("dc cvac, %0" :: "r"(base + vm_descs[id].dtb_off + off) : "memory");
        __asm__ volatile("dsb ish; ic ialluis; dsb ish; isb" ::: "memory");
    }
#endif
    vuart_init(&vm->vu);
    memset(&vm->virtio, 0, sizeof(vm->virtio));
    vgic_reset(&vm->vgic, vm_descs[id].n_vcpu);
    obs_vcpu_reset_vm(id);

    {
        /* Secondary vCPUs wait for PSCI CPU_ON. */
        u32 nvc = vm_descs[id].n_vcpu;
        u32 vi;

        for (vi = 0; vi < nvc; vi++) {
            struct vcpu *v = &vm->vcpus[vi];

            /* Every previous writer has retired, including FPSIMD save. */
            vcpu_scrub_private(v);
            vm_wake_retries[id * ESHINE_MAX_VCPUS + vi] = 0;
            vm_wake_retries_cval[id * ESHINE_MAX_VCPUS + vi] = 0;
            v->idx = vi;
            v->tpidr_el1 = vi;
            if (vi == 0) {
                v->psci_state = VCPU_POWER_ON;
                v->wait_state = 0UL;
                v->wait_reason = 0UL;
                v->pc = vm_descs[id].entry;
                v->sp = VM_RAM_IPA + PLAT_BOOT_SP_OFF;
                v->pstate = 0x3C5UL;
                v->gprs[0] = VM_RAM_IPA + vm_descs[id].dtb_off;
            } else {
                v->psci_state = VCPU_POWER_OFF;
                v->wait_state = 0UL;
                v->wait_reason = 0UL;
                v->psci_entry = 0UL;
                v->psci_ctx_id = 0UL;
                v->pc = 0UL;
                v->sp = 0UL;
                v->pstate = 0UL;
            }
        }
    }

#ifdef ESHINE_IO_LINUX
    if (vm_is_linux(id))
        io_linux_add(vm);
#endif
    if (stage2_build(&vm->space, vm->vmid, vm->mem, vm->n_mem,
                     vm->devices, vm->n_dev) != 0) {
        console_lock();
        vm_id_label(id);
        console_puts("stage2_build rejected config\n");
        console_unlock();
        return -1;
    }
#ifdef ESHINE_IO_LINUX
    if (vm_is_linux(id))
        io_linux_start(id - 1);
#endif
    flags = vm_slot_lock(id);
    vm_transition(vm, VM_CREATED);
    vm_slot_unlock(id, flags);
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
    /* Static pinning leaves no alternate pump for an offline CPU. */
    for (u32 vi = 0; vi < vm_vcpu_count(id); vi++) {
        u32 cpu = vm_host_cpu(id, vi);

        if (!sched_cpu_online(cpu)) {
            console_lock();
            vm_id_label(id);
            console_puts("denied: host CPU ");
            util_putdec(cpu);
            console_puts(" offline\n");
            console_unlock();
            return -1;
        }
    }
    if (!resumed && vm_is_linux(id)) {
        u32 magic = *(volatile u32 *)(vm_descs[id].ram_pa +
                                      (vm_descs[id].entry - VM_RAM_IPA) + 0x38);
        if (magic != 0x644d5241u) {
            console_lock();
            vm_id_label(id);
            console_puts("denied: Linux Image not loaded\n");
            console_puts("  bootstrap it: scripts/bootstrap.sh --fetch\n");
            console_puts("  (or --adopt --from ... ), then restart make run\n");
            console_unlock();
            return -1;
        }
    }
    if (!resumed && id != 1 && !virtio_net_attach(vm)) {
        console_puts("vm2: denied: host I/O unavailable\n");
        return -1;
    }
    if (!resumed) {
        /*
         * Flush Stage-2 entries at creation; per-vCPU EL1 sysregs are
         * reset in vm_create() and loaded on entry.
         */
        vcpu_flush_tables(vm->space.vttbr);
    }
    console_lock();
    vm_id_label(id);
    if (resumed && vm_life[id].reason == HOST_PAUSE)
        console_puts("resumed (host pause)\n");
    else if (resumed)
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
        if (vm_table[id].state == VM_CREATED) {
            memset(vm_life[id].events, 0, sizeof(vm_life[id].events));
            memset(vm_life[id].dma_rejects, 0, sizeof(vm_life[id].dma_rejects));
            vm_life[id].generation++;
            vm_life[id].con_route = (struct vm_event_route){
                .generation = vm_life[id].generation,
                .owner = id,
                .device = VM_DEV_VIRTIO_CON,
                .event = VCON_QUEUE_EVENT,
                .target = 0,
                .bound = true,
            };
        }
        vm_transition(&vm_table[id], VM_RUNNING);
    }
    vm_life[id].reserved = false;
    vm_slot_unlock(id, flags);
    if (start) {
        for (u32 vi = 0; vi < vm_vcpu_count(id); vi++)
            sched_poke_cpu(vm_host_cpu(id, vi));
    }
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
    if (vm_life[id].reserved || vm_table[id].state == VM_TEARDOWN ||
        vm_table[id].state == VM_RUNNING) {
        vm_slot_unlock(id, flags);
        vm_id_label(id);
        console_puts(start ? "denied: vmcreate first\n" : "denied: slot busy\n");
        return -1;
    }
    vm_life[id].reserved = true;
    vm_slot_unlock(id, flags);
    ret = start ? start_reserved(id) : create_reserved(id);
    if (!start && !ret) {
        flags = vm_slot_lock(id);
        err_clear_budget_locked(id);
        vm_slot_unlock(id, flags);
    }
    publish_slot(id, start && !ret);
    return ret;
}

int vm_create(u32 id) { return manage_slot(id, false); }
int vm_start(u32 id) { return manage_slot(id, true); }

/* The shell can stop only its local, single-vCPU VM between pump calls. */
static bool pause_eligible_locked(u32 id)
{
    return id == 1 && vm_vcpu_count(id) == 1 &&
           vm_host_cpu(id, 0) == cpu_id() && !vm_life[id].reserved &&
           !vm_life[id].active && vm_table[id].state == VM_RUNNING &&
           !vwdg_armed_locked(id) && !(vm_table[id].vcpus[0].vtimer_ctl & 1UL);
}

/*
 * VM1 MMIO runs synchronously on the shell CPU, has no network attachment
 * or permitted vsock peer, and takes console input only from this shell.
 * Check the idle block ring outside the slot lock. No queue is consumed.
 */
static bool pause_devices_idle(const struct eshine_vm *vm)
{
    const struct virtio_mmio *blk = &vm->virtio;
    struct virtq_view q;
    u16 pending;

    if (sched_console_owner == &vm->vcpus[0] || vuart_rx_has_data(&vm->vu) ||
        vm->vu.tx_len || vm->vnet.attached || vm->vrng.regs.status ||
        vm->vrng.vq.pfn || vm->vrng.regs.int_pend || vm->vcon.regs.status ||
        vm->vcon.regs.int_pend || vm->vcon.ctrl_count || vm->vsock.regs.status ||
        vm->vsock.regs.int_pend || vm->vsock.rx_count || blk->regs.int_pend)
        return false;
    for (u32 i = 0; i < VIRTIO_CON_QUEUES; i++)
        if (vm->vcon.vq[i].pfn)
            return false;
    for (u32 i = 0; i < VIRTIO_CON_MAX_PORTS; i++)
        if (vm->vcon.ports[i].rx_count || vm->vcon.ports[i].tx_len)
            return false;
    for (u32 i = 0; i < VIRTIO_VSOCK_QUEUES; i++)
        if (vm->vsock.vq[i].pfn)
            return false;

    if (!blk->regs.status && !blk->vq.pfn)
        return true;
    return blk->regs.status == (VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER |
                           VIRTIO_STATUS_DRIVER_OK) &&
           blk->regs.queue_align == VIRTQ_PAGE_SIZE && virtq_map(vm, blk->vq.pfn,
                   blk->vq.num, VIRTIO_QUEUE_MAX, &q) &&
           virtq_avail_pending(&q, blk->vq.last_avail, &pending) && !pending &&
           q.used->idx == blk->vq.last_avail;
}

static bool reserve_pause(u32 id)
{
    u64 flags, generation;
    bool ready;

    if (id != 1)
        return false;
    flags = vm_slot_lock(id);
    ready = pause_eligible_locked(id);
    generation = vm_life[id].generation;
    vm_slot_unlock(id, flags);
    if (!ready || !pause_devices_idle(&vm_table[id]))
        return false;

    flags = vm_slot_lock(id);
    ready = pause_eligible_locked(id) && vm_life[id].generation == generation;
    if (ready) {
        vm_life[id].reserved = true;
        vm_life[id].reason = HOST_PAUSE;
        vm_transition(&vm_table[id], VM_PAUSED);
    }
    vm_slot_unlock(id, flags);
    return ready;
}

int vm_pause(u32 id)
{
    if (!reserve_pause(id))
        return -1;
    vm_finish_drain(id, HOST_PAUSE);
    return 0;
}

static bool reserve_reset(u32 id)
{
    u64 flags;
    bool ready;

    if (id != 1)
        return false;
    flags = vm_slot_lock(id);
    ready = !vm_life[id].reserved && !vm_life[id].active &&
            vm_table[id].state == VM_PAUSED;
    if (ready) {
        vm_life[id].reserved = true;
        vm_life[id].reason = HOST_RESET;
        vm_transition(&vm_table[id], VM_TEARDOWN);
    }
    vm_slot_unlock(id, flags);
    return ready;
}

static void revoke_con_event_locked(u32 id, u64 generation)
{
    struct vm_event_route *route = &vm_life[id].con_route;

    if (route->owner == id && route->generation == generation)
        route->bound = false;
}

/*
 * Scrub private EL2 state belonging to a retiring VM without wiping explicit
 * shared memory (PLAT_XVM_SHM_PA), persistent diagnostics (.reboot_record),
 * lifetime counters, or in-place loader guest RAM.
 */
static void vm_scrub_private_state(struct eshine_vm *vm, u32 id)
{
    for (u32 vi = 0; vi < ESHINE_MAX_VCPUS; vi++) {
        vcpu_scrub_private(&vm->vcpus[vi]);
        vm_wake_retries[id * ESHINE_MAX_VCPUS + vi] = 0;
        vm_wake_retries_cval[id * ESHINE_MAX_VCPUS + vi] = 0;
    }
    vgic_reset(&vm->vgic, vm_descs[id].n_vcpu);
    vuart_init(&vm->vu);
    memset(&vm->virtio, 0, sizeof(vm->virtio));
    vm_reset_virtio_devices(vm);
    sched_frt_reset_vm(id);
    memset(vm->mem, 0, sizeof(vm->mem));
    memset(vm->devices, 0, sizeof(vm->devices));
    vm->n_mem = 0;
    vm->n_dev = 0;
    vm->vmid = id;
}

/* Only the last departure, or the closer of an idle slot, gets here. */
static u64 retire_slot(u32 id, u64 reason)
{
    struct eshine_vm *vm = &vm_table[id];
    struct vcpu *owner = sched_console_owner;
    bool pre_stopped = (reason != VCPU_YIELD && reason != HOST_PAUSE);
    bool retiring_dead = false;
    u64 flags;

    vm->vu.flush_at = 0;
    vuart_tx_flush(&vm->vu, id);
    if (owner && vm_of_vcpu(owner) == vm) {
        sched_console_owner = NULL;
        if (reason == HOST_KILL)
            console_puts("console -> host\n");
    }
    if (pre_stopped) {
#ifdef ESHINE_IO_LINUX
        if (vm_is_linux(id) && io_linux_stop(id - 1) != IO_STOPPED)
            return VCPU_FAULT; /* Leave reservation and all mappings pinned. */
#endif
        vm_reset_virtio_devices(vm);
    }
    vcpu_flush_tables(vm->space.vttbr);
    flags = vm_slot_lock(id);
    if (reason != HOST_PAUSE) {
        reason = err_drain_locked(id, reason);
        if (reason != VCPU_YIELD) {
#ifdef ESHINE_IO_LINUX
            if (!pre_stopped && vm_is_linux(id)) {
                vm_slot_unlock(id, flags);
                if (io_linux_stop(id - 1) != IO_STOPPED)
                    return VCPU_FAULT;
                flags = vm_slot_lock(id);
            }
#endif
            revoke_con_event_locked(id, vm_life[id].generation);
            stage2_destroy(&vm->space);
            retiring_dead = true;
        }
    }
    vm_slot_unlock(id, flags);
    if (retiring_dead) {
        vm_scrub_private_state(vm, id);
        flags = vm_slot_lock(id);
        vm_transition(vm, VM_DEAD);
        vm_life[id].reserved = (reason == VCPU_RESET || reason == HOST_RESET);
        vm_slot_unlock(id, flags);
    } else {
        flags = vm_slot_lock(id);
        vm_life[id].reserved = false;
        vm_slot_unlock(id, flags);
    }

    console_lock();
    vm_id_label(id);
    if (reason == HOST_KILL)
        console_puts("killed (host authority)\n");
    else if (reason == HOST_PAUSE)
        console_puts("paused by host (vmrun to resume)\n");
    else if (reason == VCPU_YIELD)
        console_puts("yielded -> PAUSED (vmrun to resume)\n");
    else
        console_puts(reason == VCPU_FAULT ? "faulted -> VM_DEAD\n" : "VM_DEAD\n");
    console_unlock();
    return reason;
}

static bool restart_reserved(u32 id)
{
    bool restart = !create_reserved(id) && !start_reserved(id);

    publish_slot(id, restart);
    return restart;
}

void vm_finish_drain(u32 id, u64 reason)
{
    if (retire_slot(id, reason) == VCPU_RESET && !restart_reserved(id))
        console_puts("PSCI reset failed\n");
}

int vm_reset(u32 id)
{
    if (!reserve_reset(id))
        return -1;
    console_lock();
    vm_id_label(id);
    console_puts("host reset accepted\n");
    console_unlock();
    if (retire_slot(id, HOST_RESET) != HOST_RESET)
        return 1;
    return restart_reserved(id) ? 0 : 1;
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
    if (vm_life[id].reserved || (vm->state != VM_CREATED &&
        vm->state != VM_PAUSED && vm->state != VM_RUNNING)) {
        vm_slot_unlock(id, flags);
        vm_id_label(id);
        console_puts("kill denied (dead or never created)\n");
        return -1;
    }
    vm_transition(vm, VM_TEARDOWN);
    vm_life[id].reserved = true;
    vm_life[id].reason = HOST_KILL;
    idle = !vm_life[id].active;
    vm_slot_unlock(id, flags);
    if (idle) {
        vm_finish_drain(id, HOST_KILL);
    } else {
        u64 start, freq, now;

        /* Wake sleeping pumps and wait briefly for remote vCPUs to drain. */
        for (u32 vi = 0; vi < vm_vcpu_count(id); vi++)
            sched_poke_cpu(vm_host_cpu(id, vi));
        __asm__ volatile("mrs %0, cntpct_el0" : "=r"(start));
        __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
        while (__atomic_load_n(&vm_life[id].reserved, __ATOMIC_ACQUIRE) &&
               vm->state == VM_TEARDOWN) {
#ifdef ESHINE_IO_LINUX
            if (vm_is_linux(id) && io_linux_frozen(id - 1))
                return -1;
#endif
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
#ifdef ESHINE_IO_LINUX
    if (vm_is_linux(id) && (io_linux_frozen(id - 1) || vm->state == VM_TEARDOWN))
        return -1;
#endif
    return 0;
}
