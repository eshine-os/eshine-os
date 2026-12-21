/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "kernel/include/err_handler.h"
#include "arch/arm64/include/mm.h"
#include "kernel/include/console.h"
#include "kernel/include/dtb.h"
#include "kernel/include/panic.h"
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
    u64 flags, old;
    u32 failed;
    unsigned long *lock;

    if (id >= ESHINE_MAX_VMS)
        panic("invalid VM slot");
    lock = &vm_life[id].lock;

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
                     :: "r"(&vm_life[id].lock), "r"(flags) : "memory");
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

bool vm_transition(struct eshine_vm *vm, enum vm_state next)
{
    if (next >= VM_STATE_MAX || !allowed[vm->state][next])
        panic("vm_transition: illegal state transition");
    vm->state = next;
    return true;
}

/* Only active guest dispatch or the reserved slot owner may sample this.
 * Neither can overlap publication of another generation. */
u64 vm_device_generation(const struct eshine_vm *vm)
{
    if (!vm || vm->vmid >= ESHINE_MAX_VMS || vm != &vm_table[vm->vmid])
        return 0;
    return vm_life[vm->vmid].generation;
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

    vm->vmid = id;
    virtio_net_reset(vm);
    virtio_rng_reset(vm);
    virtio_con_reset(vm);
    virtio_vsock_reset(vm);
    sched_frt_reset_vm(id);
    vm->n_mem = 1;
    vm->mem[0].ipa  = VM_RAM_IPA;
    vm->mem[0].pa   = vm_geo[id].ram_pa;
    vm->mem[0].size = vm_geo[id].ram_size;
    vm->mem[0].attr = S2_ATTR_NORMAL;
    if (!vm_dma_plan_valid(vm)) {
        console_puts("denied: invalid DMA policy\n");
        return -1;
    }
    if (id == 0 || id == 1) {
        vm->mem[1] = vm_xvm_window;
        if (vm_xvm_acl_flags[id])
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
    vm->n_dev = 4;
    if (id != 1) {
        vm->devices[vm->n_dev].ipa  = VIRTIO_NET_BASE;
        vm->devices[vm->n_dev].pa   = 0;
        vm->devices[vm->n_dev].size = 0x1000UL;
        vm->devices[vm->n_dev].attr = S2_ATTR_EMULATED;
        vm->devices[vm->n_dev].dev  = VM_DEV_VIRTIO_NET;
        vm->n_dev++;
    }
    vm->devices[vm->n_dev].ipa  = VIRTIO_RNG_BASE;
    vm->devices[vm->n_dev].pa   = 0;
    vm->devices[vm->n_dev].size = 0x1000UL;
    vm->devices[vm->n_dev].attr = S2_ATTR_EMULATED;
    vm->devices[vm->n_dev].dev  = VM_DEV_VIRTIO_RNG;
    vm->n_dev++;
    vm->devices[vm->n_dev].ipa  = VIRTIO_CON_BASE;
    vm->devices[vm->n_dev].pa   = 0;
    vm->devices[vm->n_dev].size = 0x1000UL;
    vm->devices[vm->n_dev].attr = S2_ATTR_EMULATED;
    vm->devices[vm->n_dev].dev  = VM_DEV_VIRTIO_CON;
    vm->n_dev++;
    vm->devices[vm->n_dev].ipa  = VIRTIO_VSOCK_BASE;
    vm->devices[vm->n_dev].pa   = 0;
    vm->devices[vm->n_dev].size = 0x1000UL;
    vm->devices[vm->n_dev].attr = S2_ATTR_EMULATED;
    vm->devices[vm->n_dev].dev  = VM_DEV_VIRTIO_VSOCK;
    vm->n_dev++;
    {
        /* Secondary vCPUs wait for PSCI CPU_ON. */
        u32 nvc = vm_geo[id].n_vcpu;
        u32 vi;

        for (vi = 0; vi < nvc; vi++) {
            struct vcpu *v = &vm->vcpus[vi];

            /* Every previous writer has retired, including FPSIMD save. */
            memset(v, 0, sizeof(*v));
            vm_wake_retries[id * ESHINE_MAX_VCPUS + vi] = 0;
            vm_wake_retries_cval[id * ESHINE_MAX_VCPUS + vi] = 0;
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
           vm_cpu_map[id][0] == cpu_id() && !vm_life[id].reserved &&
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
        vm->vu.tx_len || vm->vnet.attached || vm->vrng.status ||
        vm->vrng.vq.pfn || vm->vrng.int_pend || vm->vcon.status ||
        vm->vcon.int_pend || vm->vcon.ctrl_count || vm->vsock.status ||
        vm->vsock.int_pend || vm->vsock.rx_count || blk->int_pend)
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

    if (!blk->status && !blk->queue_pfn)
        return true;
    return blk->status == (VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER |
                           VIRTIO_STATUS_DRIVER_OK) &&
           blk->queue_align == 4096 && virtq_map(vm, blk->queue_pfn,
                   blk->queue_num, VIRTIO_QUEUE_MAX, &q) &&
           virtq_avail_pending(&q, blk->last_avail, &pending) && !pending &&
           q.used->idx == blk->last_avail;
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

/* Only the last departure, or the closer of an idle slot, gets here. */
static u64 retire_slot(u32 id, u64 reason)
{
    struct eshine_vm *vm = &vm_table[id];
    struct vcpu *owner = sched_console_owner;
    u64 flags;

    vm->vu.flush_at = 0;
    vuart_tx_flush(&vm->vu, id);
    if (owner && vm_of_vcpu(owner) == vm) {
        sched_console_owner = NULL;
        if (reason == HOST_KILL)
            console_puts("console -> host\n");
    }
    if (reason != VCPU_YIELD && reason != HOST_PAUSE) {
        virtio_net_reset(vm);
        virtio_rng_reset(vm);
        virtio_con_reset(vm);
        virtio_vsock_reset(vm);
    }
    vcpu_flush_tables(vm->space.vttbr);
    flags = vm_slot_lock(id);
    if (reason != HOST_PAUSE) {
        reason = err_drain_locked(id, reason);
        if (reason != VCPU_YIELD) {
            revoke_con_event_locked(id, vm_life[id].generation);
            vm_transition(vm, VM_DEAD);
        }
    }
    vm_life[id].reserved = reason == VCPU_RESET || reason == HOST_RESET;
    vm_slot_unlock(id, flags);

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
        __asm__ volatile("dsb ishst\n\tsev" ::: "memory");
        __asm__ volatile("mrs %0, cntpct_el0" : "=r"(start));
        __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
        while (__atomic_load_n(&vm_life[id].reserved, __ATOMIC_ACQUIRE) &&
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
