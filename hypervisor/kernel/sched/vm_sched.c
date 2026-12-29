/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "kernel/include/spinlock.h"
#include "arch/arm64/include/mm.h"
#include "kernel/include/console.h"
#include "kernel/include/obs.h"
#include "kernel/include/shell.h"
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

/* A zero tag is VM0 vCPU0. Reserve all ones for an unbound timer. */
#define VTIMER_VI_BITS 4U
#define VTIMER_VI_MASK ((1U << VTIMER_VI_BITS) - 1U)
_Static_assert(ESHINE_MAX_VCPUS <= VTIMER_VI_MASK + 1U, "timer vCPU tag");
_Static_assert(ESHINE_MAX_VMS <= (~0U >> VTIMER_VI_BITS), "timer VM tag");
static u32 timer_owner[VM_HOST_CPUS] = { [0 ... VM_HOST_CPUS - 1] = ~0U };
static u64 timer_generation[VM_HOST_CPUS];
/* Bound repeated wakes when a guest fails to rearm its timer. */
u16 vm_wake_retries[ESHINE_MAX_VMS * ESHINE_MAX_VCPUS];
u64 vm_wake_retries_cval[ESHINE_MAX_VMS * ESHINE_MAX_VCPUS];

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

static bool vm_on_cpu(u32 id, u32 cpu)
{
    u32 vi;

    for (vi = 0; vi < ESHINE_MAX_VCPUS; vi++) {
        if (vm_host_cpu(id, vi) == cpu)
            return true;
    }
    return false;
}

u32 vm_vtimer_slot(u32 cpu)
{
    if (cpu >= VM_HOST_CPUS)
        return ESHINE_MAX_VMS;
    u32 id = timer_owner[cpu] >> VTIMER_VI_BITS;

    return id < ESHINE_MAX_VMS ? id : ESHINE_MAX_VMS;
}

/* Caller holds the slot lock. Recall also accepts a sleeping vCPU. */
static struct vcpu *timer_owner_locked(u32 cpu, u32 id)
{
    u32 vi = timer_owner[cpu] & VTIMER_VI_MASK;

    if (vm_table[id].state != VM_RUNNING ||
        timer_generation[cpu] != vm_life[id].generation ||
        vi >= vm_vcpu_count(id) || vm_host_cpu(id, vi) != cpu)
        return NULL;
    return &vm_table[id].vcpus[vi];
}

struct vcpu *vm_vtimer_runnable_owner(u32 cpu)
{
    u32 id = vm_vtimer_slot(cpu);
    struct vcpu *v = id < ESHINE_MAX_VMS ? timer_owner_locked(cpu, id) : NULL;

    return v && psci_vcpu_can_wake_wfi(v->psci_state) &&
           v->wait_state == 0UL ? v : NULL;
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
    return el2_spin_acquire(&trail_lk, false, true);
}

static void trail_unlock(u64 d)
{
    el2_spin_release(&trail_lk, d, true);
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

        if (shell_interrupted())
            break;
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

            if (vm_host_cpu(id, vi) != cpu_id())
                continue;
            if (!psci_vcpu_can_wake_wfi(v->psci_state))
                continue;
            if (v->wait_state != 1UL || v->wait_reason != VCPU_WAIT_TIMER)
                continue;
            if (!(v->vtimer_ctl & 1UL))
                continue;
            if (v->vtimer_cval > now) {
                timer_request_deadline(v->vtimer_cval + v->cntvoff_el2);
                continue;
            }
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

/* Admission pins the route until the last active vCPU leaves. */
static bool con_event_ready(struct eshine_vm *vm, u32 id, u32 vi)
{
    const struct vm_lifetime *life = &vm_life[id];
    const struct vm_event_route *route = &life->con_route;

    return route->bound && route->owner == id && vm->vmid == id &&
           route->generation == life->generation &&
           route->device == VM_DEV_VIRTIO_CON &&
           route->event == VCON_QUEUE_EVENT && route->target == vi &&
           route->target < vm_vcpu_count(id) &&
           virtio_con_irq_ready(vm) &&
           vgic_spi_enabled(&vm->vgic, GIC_SPI_VCON);
}

/* Poll the NIC outside the distributor lock, both at WFI and before entry. */
static bool ext_pending(struct eshine_vm *vm, u32 vi)
{
    return vi == 0 && vm->vmid == 2 &&
           vgic_spi_enabled(&vm->vgic, GIC_SPI_EXT) && virtio_ext_pending(vm);
}

static bool run_admitted(u32 id, u32 vi, u64 *result)
{
    struct eshine_vm *vm = &vm_table[id];
    struct vcpu *v = &vm->vcpus[vi];
    u64 reason, rem_ticks = SCHED_QUANTUM_TICKS;

    if (vm->state != VM_RUNNING)
        return false;
    if (!sched_frt_admit(id, vi, &rem_ticks))
        return false;
    if (psci_vcpu_can_wake_wfi(v->psci_state) && v->wait_state == 1UL) {
        bool ext_virtio_irq =
            (virtio_rng_irq_ready(vm) &&
             vgic_spi_enabled(&vm->vgic, GIC_SPI_VRNG)) ||
            con_event_ready(vm, id, vi) ||
            (virtio_vsock_irq_ready(vm) &&
             vgic_spi_enabled(&vm->vgic, GIC_SPI_VSOCK));

        if (vgic_sgi_pending(&vm->vgic, vi) || ext_pending(vm, vi) ||
            vgic_spi_pending_for(&vm->vgic, vi) ||
            vgic_vcpu_has_pending(v) ||
            (vi == 0 && (v->wait_reason != VCPU_WAIT_TIMER ||
                         sched_console_owner == v ||
                         ext_virtio_irq ||
                         (vuart_rx_irq_ready(&vm->vu) &&
                          vgic_spi_enabled(&vm->vgic, GIC_SPI_UART))) &&
             ((vuart_rx_irq_ready(&vm->vu) &&
               vgic_spi_enabled(&vm->vgic, GIC_SPI_UART)) ||
              (virtio_irq_ready(vm) &&
               vgic_spi_enabled(&vm->vgic, GIC_SPI_VIRTIO)) ||
              (virtio_net_irq_ready(vm) &&
               vgic_spi_enabled(&vm->vgic, GIC_SPI_VNET)) ||
              ext_virtio_irq))) {
            v->wait_state = 0UL;
            obs_vcpu_mark_ready(id, vi, true);
        }
        else if (v->wait_reason == VCPU_WAIT_TIMER &&
                 (v->vtimer_ctl & 1UL)) {
            u64 now_pump;

            __asm__ volatile("mrs %0, cntvct_el0" : "=r"(now_pump));
            if (v->vtimer_cval > now_pump) {
                timer_request_deadline(v->vtimer_cval + v->cntvoff_el2);
                return false;
            }
            u16 slot = (u16)(id * ESHINE_MAX_VCPUS + vi);

            if (vm_wake_retries_cval[slot] != v->vtimer_cval) {
                vm_wake_retries_cval[slot] = v->vtimer_cval;
                vm_wake_retries[slot] = 0;
            }
            ++vm_wake_retries[slot];
            if (vm_wake_retries[slot] > 2000) {
                if (vm_wake_retries[slot] == 2001) {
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
    v->slice_left = (rem_ticks < SCHED_QUANTUM_TICKS) ? rem_ticks
                                                      : SCHED_QUANTUM_TICKS;
    /*
     * Mask IRQs before loading the virtual interface so host interrupts cannot
     * race with per-vCPU LR restore, queue drain, or timer setup.
     */
    __asm__ volatile("msr daifset, #2");
    cur_vcpu = v;
    vgic_vcpu_load(v);
    if (v->wait_state == 2UL) {
        if (v->wait_reason == VCPU_WAIT_TIMER) {
            if (vgic_ppi_enabled(&vm->vgic, vi, GIC_PPI_VTIMER)) {
                vgic_inject_vtimer(vgic_ppi_prio(&vm->vgic, vi,
                                                 GIC_PPI_VTIMER));
            }
            trail_add(5, v->vtimer_ctl, v->vtimer_cval);
        }
        v->wait_state = 0UL;
        v->wait_reason = 0UL;
        obs_vcpu_mark_ready(id, vi, true);
    }
    if (vi < ESHINE_MAX_VCPUS) {
        u32 sintid;
        u8 sprio;

        while (vgic_sgi_take(&vm->vgic, vi, &sintid, &sprio)) {
            vgic_inject_sgi(sintid, sprio);
        }
        /* SGIs take priority. A deasserted level must also be routed. */
        vgic_route_ext(ext_pending(vm, vi));
    }
    {
        u32 spi_id;
        u8 spi_prio;

        while (vgic_spi_take(&vm->vgic, vi, &spi_id, &spi_prio)) {
            vgic_vcpu_inject_spi(v, spi_id, spi_prio);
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
    if (vi == 0 && virtio_rng_irq_ready(vm) &&
        vgic_spi_enabled(&vm->vgic, GIC_SPI_VRNG)) {
        vgic_inject_virtio_spi(GIC_SPI_VRNG);
    }
    if (vi == 0 && con_event_ready(vm, id, vi)) {
        vgic_inject_virtio_spi(GIC_SPI_VCON);
    }
    if (vi == 0 && virtio_vsock_irq_ready(vm) &&
        vgic_spi_enabled(&vm->vgic, GIC_SPI_VSOCK)) {
        vgic_inject_virtio_spi(GIC_SPI_VSOCK);
    }
    /* Load the guest timer last to minimize the interval before entry. */
    fpsimd_load(v);
    vcpu_sysregs_load(v);
    __asm__ volatile("msr cntv_cval_el0, %0" :: "r"(v->vtimer_cval));
    __asm__ volatile("msr cntv_ctl_el0, %0" :: "r"(v->vtimer_ctl));
    /*
     * Publish the timer owner only after loading this incarnation's hardware
     * timer, with IRQs still masked.
     */
    timer_generation[cpu_id()] = vm_life[id].generation;
    timer_owner[cpu_id()] = (id << VTIMER_VI_BITS) | vi;
    sched_frt_enter(id, vi);
    obs_enter_guest(cpu_id(), id, vi);
    reason = vcpu_run(v, vm->space.vttbr, vm->space.vtcr);
    obs_leave_guest(cpu_id(), id, vi);
    vm_quanta[id]++;

    /* Mask IRQs before saving the timer so its state stays with this vCPU. */
    __asm__ volatile("msr daifset, #2");
    sched_frt_leave(id);
    __asm__ volatile("mrs %0, cntv_ctl_el0" : "=r"(v->vtimer_ctl));
    __asm__ volatile("mrs %0, cntv_cval_el0" : "=r"(v->vtimer_cval));
    vcpu_sysregs_save(v);
    vgic_vcpu_save(v);
    fpsimd_save(v);
    cur_vcpu = NULL;
    __asm__ volatile("msr daifclr, #2");
    if (reason == VCPU_PREEMPT) {
        vm_count_event(v, VM_EXIT_PREEMPT);
        sched_preempts++;
        vm_preempt_tick(id);
        obs_vcpu_mark_ready(id, vi, false);
    } else if (reason == VCPU_WAIT) {
        vm_count_event(v, VM_EXIT_WAIT);
        v->pc += 4;
        v->wait_state = 1UL;
        v->wait_reason = (v->vtimer_ctl & 1UL) ? VCPU_WAIT_TIMER
                                               : VCPU_WAIT_RX;
        trail_add(1, v->wait_reason, v->vtimer_cval);
        __asm__ volatile("dmb ish");
        if (vgic_vcpu_has_pending(v) || vgic_spi_pending_for(&vm->vgic, vi)) {
            v->wait_state = 0UL;
            obs_vcpu_mark_ready(id, vi, true);
        } else if (sched_console_owner == v &&
                   vuart_rx_irq_ready(&vm->vu) &&
                   vgic_spi_enabled(&vm->vgic, GIC_SPI_UART)) {
            v->wait_state = 0UL;
            obs_vcpu_mark_ready(id, vi, true);
            trail_add(16, ((u64)id << 4) | vi, v->wait_reason);
        } else {
            obs_vcpu_park(id, vi);
            if (v->wait_reason == VCPU_WAIT_TIMER)
                timer_request_deadline(v->vtimer_cval + v->cntvoff_el2);
        }
    } else if (reason == VCPU_OFF) {
        vgic_vcpu_reset(v);
        v->vtimer_ctl = 0UL;
        v->vtimer_cval = 0UL;
        v->wait_state = 0UL;
        v->wait_reason = 0UL;
        obs_vcpu_park(id, vi);
        *result = VCPU_OFF;
    } else {
        obs_vcpu_park(id, vi);
        switch (reason) {
        case VCPU_YIELD:
            vm_count_event(v, VM_EXIT_YIELD);
            break;
        case VCPU_RESET:
            vm_count_event(v, VM_EXIT_RESET);
            break;
        case VCPU_FAULT:
            vm_count_event(v, VM_EXIT_FAULT);
            break;
        case VCPU_EXIT:
            vm_count_event(v, VM_EXIT_NORMAL);
            break;
        }
        *result = reason;
    }
    return true;
}

static bool pump_run_vcpu(u32 id, u32 vi)
{
    struct eshine_vm *vm = &vm_table[id];
    struct vm_lifetime *l = &vm_life[id];
    struct vcpu *v = &vm->vcpus[vi];
    u64 flags, reason = VCPU_PREEMPT;
    bool ran, finish, psci_boot;

    if (vm->state != VM_RUNNING)
        return false;
    flags = vm_slot_lock(id);
    if (vm->state != VM_RUNNING || l->reserved || (l->active & (1U << vi)) ||
        v->psci_state == VCPU_POWER_OFF) {
        vm_slot_unlock(id, flags);
        return false;
    }
    psci_boot = (v->psci_state == VCPU_POWER_ON_PENDING);
    /* The CPU map pins each vCPU to exactly one non-reentrant pump. */
    l->active |= 1U << vi;
    vm_slot_unlock(id, flags);

    if (psci_boot) {
        u64 boot_entry = v->psci_entry;
        u64 boot_ctx = v->psci_ctx_id;

        memset(v->gprs, 0, sizeof(v->gprs));
        vcpu_sysregs_reset(v);
        vgic_vcpu_reset(v);
        v->pc = boot_entry;
        v->sp = 0UL;
        v->pstate = 0x3C5UL;
        v->gprs[0] = boot_ctx;
        v->exit_reason = VCPU_EXIT;
        v->vtimer_ctl = 0UL;
        v->vtimer_cval = 0UL;
        v->sp_el0 = 0UL;
        v->tpidr_el1 = vi;
        v->wait_reason = 0UL;
        v->wait_state = 0UL;
        vm_wake_retries[id * ESHINE_MAX_VCPUS + vi] = 0;
        vm_wake_retries_cval[id * ESHINE_MAX_VCPUS + vi] = 0;
        flags = vm_slot_lock(id);
        psci_cpu_on_publish(&v->psci_state);
        vm_slot_unlock(id, flags);
        obs_vcpu_mark_ready(id, vi, true);
    }

    ran = run_admitted(id, vi, &reason);

    flags = vm_slot_lock(id);
    if (reason == VCPU_OFF) {
        psci_cpu_off_publish(&v->psci_state);
    } else {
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
    }
    l->active &= ~(1U << vi);
    finish = !l->active && l->reserved;
    reason = l->reason;
    vm_slot_unlock(id, flags);
    if (finish)
        vm_finish_drain(id, reason);
    return ran;
}

u64 vm_psci_cpu_on(struct vcpu *caller, u64 mpidr, u64 entry, u64 ctx)
{
    struct eshine_vm *tvm = vm_of_vcpu(caller);
    u32 id = (u32)tvm->vmid;
    u32 vi = 0U;
    u64 flags, ret;

    if (!psci_mpidr_to_vcpu(mpidr, vm_vcpu_count(id), &vi))
        return PSCI_RET_INVALID_PARAMS;
    if (!sched_cpu_online(vm_host_cpu(id, vi)))
        return PSCI_RET_DENIED;
    flags = vm_slot_lock(id);
    {
        struct vcpu *tv = &tvm->vcpus[vi];
        bool running = (tvm->state == VM_RUNNING && !vm_life[id].reserved);
        bool active = (vm_life[id].active & (1U << vi)) != 0U;

        ret = psci_cpu_on_begin(&tv->psci_state, running, active, entry,
                                tvm->mem[0].ipa, tvm->mem[0].size);
        if (ret == PSCI_RET_SUCCESS) {
            tv->psci_entry = entry;
            tv->psci_ctx_id = ctx;
        }
    }
    vm_slot_unlock(id, flags);
    if (ret == PSCI_RET_SUCCESS)
        sched_poke_cpu(vm_host_cpu(id, vi));
    return ret;
}

u64 vm_psci_affinity_info(struct vcpu *caller, u64 mpidr)
{
    struct eshine_vm *avm = vm_of_vcpu(caller);
    u32 id = (u32)avm->vmid;
    u32 vi = 0U;
    u32 state;
    u64 flags;

    if (!psci_mpidr_to_vcpu(mpidr, vm_vcpu_count(id), &vi))
        return PSCI_RET_DENIED;
    flags = vm_slot_lock(id);
    state = avm->vcpus[vi].psci_state;
    vm_slot_unlock(id, flags);
    return psci_power_to_aff(state);
}

static bool vm_all_parked(struct eshine_vm *vm)
{
    u32 vn = vm_vcpu_count(vm->vmid);
    u32 vi;

    for (vi = 0; vi < vn; vi++) {
        if (psci_vcpu_can_wake_wfi(vm->vcpus[vi].psci_state) &&
            vm->vcpus[vi].wait_state != 1UL)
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
        u32 lid = vm_vtimer_slot(cpu_id());
        bool stale = true;

        sched_vtimer_recall[cpu_id()] = 0UL;
        if (lid < ESHINE_MAX_VMS) {
            u64 flags = vm_slot_lock(lid);

            stale = !timer_owner_locked(cpu_id(), lid);
            vm_slot_unlock(lid, flags);
        }
        if (stale)
            vgic_wake_waiter();
        else
            rr_next = lid;
    }
    /* Updating the next start must not select the same VM twice this pass. */
    u32 start = rr_next;

    for (n = 0; n < ESHINE_MAX_VMS; n++) {
        u32 id = (start + n) % ESHINE_MAX_VMS;

        if (!vm_on_cpu(id, cpu_id()))
            continue;
        {
            u32 vi;

            for (vi = 0; vi < vm_vcpu_count(id); vi++) {
                if (vm_host_cpu(id, vi) != cpu_id())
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


void pump_cpu(u32 cpu)
{
    for (;;) {
        u32 id, vi;
        bool ran = false;

        __atomic_store_n(&sched_wake_pending[cpu], 0UL, __ATOMIC_RELAXED);
        __asm__ volatile("dmb ish" ::: "memory");
        for (id = 0; id < ESHINE_MAX_VMS; id++) {
            if (vm_table[id].state != VM_RUNNING)
                continue;
            for (vi = 0; vi < vm_vcpu_count(id); vi++) {
                if (vm_host_cpu(id, vi) != cpu)
                    continue;
                if (pump_run_vcpu(id, vi))
                    ran = true;
            }
        }
        if (!ran) {
            obs_enter_idle(cpu);
            __asm__ volatile("msr daifset, #2" ::: "memory");
            if (!__atomic_load_n(&sched_wake_pending[cpu], __ATOMIC_ACQUIRE))
                __asm__ volatile("wfi" ::: "memory");
            __asm__ volatile("msr daifclr, #2\n\tisb" ::: "memory");
            obs_leave_idle(cpu);
        }
    }
}
