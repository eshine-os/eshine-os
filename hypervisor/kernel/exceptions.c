/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#if defined(ESHINE_IO_TEST) || defined(ESHINE_IO_LINUX)
#include "io/io.h"
#endif
#include "kernel/include/err_handler.h"
#include "kernel/include/exc_policy.h"
#include "drivers/include/gicv3.h"
#include "drivers/include/timer.h"
#include "drivers/include/vuart.h"
#include "kernel/include/backtrace.h"
#include "kernel/include/cntp.h"
#include "kernel/include/console.h"
#include "kernel/include/obs.h"
#include "kernel/include/mmio.h"
#include "kernel/include/sched.h"
#include "kernel/include/types.h"
#include "kernel/include/util.h"
#include "kernel/include/vcpu.h"
#include "kernel/include/vm_internal.h"

void el2_sync(void)
{
    u64 esr, far, elr;

    __asm__ volatile("mrs %0, esr_el2" : "=r"(esr));
    __asm__ volatile("mrs %0, far_el2" : "=r"(far));
    __asm__ volatile("mrs %0, elr_el2" : "=r"(elr));
    console_puts("\n[EXC] unexpected synchronous exception at EL2\n");
    console_puts("  ESR_EL2 = 0x");
    console_puthex(esr);
    console_puts(" (EC=0x");
    console_puthex((esr >> 26) & 0x3F);
    console_puts(")  FAR_EL2 = 0x");
    console_puthex(far);
    console_puts("\n  ELR_EL2 = 0x");
    console_puthex(elr);
    console_puts("\n");
    el2_backtrace_dump((u64)__builtin_frame_address(0), elr);
    console_puts("halting (WFI)\n");
    for (;;)
        __asm__ volatile("wfi");
}

/* Both paths charge the active vCPU, only guest IRQs can preempt here. */
static bool handle_host_tick(bool guest)
{
    bool preempt = false;

    bool tick = timer_handler();
    u32 woke = sched_vtimer_sweep();

    if (tick)
        trail_add(guest ? 13 : 11, timer_ticks(), cur_vcpu ? 1 : 0);
    if (cur_vcpu) {
        if (tick && cur_vcpu->slice_left)
            cur_vcpu->slice_left--;
        if (sched_frt_charge(cur_vcpu, tick))
            cur_vcpu->slice_left = 0;
        if (guest && (woke || !cur_vcpu->slice_left)) {
            cur_vcpu->exit_reason = VCPU_PREEMPT;
            preempt = true;
        }
    }
    if (woke && !guest)
        __atomic_store_n(&sched_wake_pending[cpu_id()], 1UL, __ATOMIC_RELEASE);
    gicv3_eoi_dir(GIC_PPI_HPTIMER);
    return preempt;
}

static void host_vtimer_irq(void)
{
    __atomic_store_n(&sched_wake_pending[cpu_id()], 1UL, __ATOMIC_RELEASE);
    trail_add(15, timer_ticks(), cur_vcpu ? 1 : 0);
    if (sched_vtimer_sweep()) {
        trail_add(6, 1, 0);
        vgic_wake_waiter();
    } else if (vtimer_inflight()) {
        trail_add(7, 0, 0);
        gicv3_eoi_drop(GIC_PPI_VTIMER);
        sched_vtimer_recall[cpu_id()] = 1UL;
    } else {
        trail_add(8, 0, 0);
        /*
         * A vCPU may still be entering WFI. Clearing CNTV_CTL here would
         * make its timer wait look like an RX wait.
         */
        u32 slot = vm_vtimer_slot(cpu_id());
        if (slot >= ESHINE_MAX_VMS) {
            gicv3_eoi_drop(GIC_PPI_VTIMER);
            return;
        }
        u64 flags = vm_slot_lock(slot);
        struct vcpu *ov = vm_vtimer_runnable_owner(cpu_id());
        struct eshine_vm *ovm = ov ? vm_of_vcpu(ov) : NULL;

        gicv3_eoi_drop(GIC_PPI_VTIMER);
        if (ovm && vgic_ppi_enabled(&ovm->vgic, ov->idx, GIC_PPI_VTIMER)) {
            vgic_vcpu_inject_lr(ov, vgic_make_vtimer_lr(
                vgic_ppi_prio(&ovm->vgic, ov->idx, GIC_PPI_VTIMER)));
            trail_add(16, 1, 0);
        }
        vm_slot_unlock(slot, flags);
    }
}

static void guest_vtimer_irq(void)
{
    u32 slot = vm_vtimer_slot(cpu_id());
    if (slot >= ESHINE_MAX_VMS) {
        gicv3_eoi_drop(GIC_PPI_VTIMER);
        return;
    }
    u64 flags = vm_slot_lock(slot);
    struct vcpu *ov = vm_vtimer_runnable_owner(cpu_id());

    gicv3_eoi_drop(GIC_PPI_VTIMER);
    trail_add(14, timer_ticks(), cur_vcpu ? 1 : 0);
    if (ov == cur_vcpu) {
        vgic_inject_vtimer(vgic_ppi_prio(&vm_of_vcpu(cur_vcpu)->vgic, cur_vcpu->idx,
                                         GIC_PPI_VTIMER));
    } else if (ov) {
        vgic_vcpu_inject_lr(ov, vgic_make_vtimer_lr(
            vgic_ppi_prio(&vm_of_vcpu(ov)->vgic, ov->idx, GIC_PPI_VTIMER)));
        trail_add(17, 1, 0);
    }
    vm_slot_unlock(slot, flags);
}

static u64 dispatch_irq(bool guest)
{
    u64 intid = gicv3_claim();
#if defined(ESHINE_IO_TEST) || defined(ESHINE_IO_LINUX)
    if (intid >= 8192) {
        io_lpi(intid);
        gicv3_eoi_drop(intid);
        return 0;
    }
#endif

    if (guest)
        vm_count_event(cur_vcpu, VM_TRAP_IRQ);
    if (intid == GIC_SGI_WAKE) {
        gicv3_eoi_dir(intid);
        /* Re-enter the local pump to drain queued virtual interrupts. */
        if (guest)
            cur_vcpu->exit_reason = VCPU_PREEMPT;
        return guest;
    }
    if (intid == GIC_PPI_HPTIMER)
        return handle_host_tick(guest);
    if (intid == GIC_PPI_VTIMER) {
        if (guest)
            guest_vtimer_irq();
        else
            host_vtimer_irq();
        return 0;
    }
    if (intid == GIC_PPI_MI) {
        if (guest)
            vgic_handle_mi(cur_vcpu);
        else
            vgic_mi_disarm();
    }
    if (intid != IAR_SPURIOUS)
        gicv3_eoi_dir(intid);
    return 0;
}

void el2_irq_host(void)
{
    (void)dispatch_irq(false);
}

void el2_unexpected(u32 slot) __attribute__((noreturn));

u64 el2_irq_guest(void)
{
    u64 spsr, elr, preempt;

    if (!cur_vcpu)
        el2_unexpected(EXC_SLOT_LOWER_A64_IRQ);
    __asm__ volatile("mrs %0, spsr_el2" : "=r"(spsr));
    __asm__ volatile("mrs %0, elr_el2" : "=r"(elr));
    preempt = dispatch_irq(true);

    if (vm_of_vcpu(cur_vcpu)->state != VM_RUNNING) {
        cur_vcpu->exit_reason = VCPU_PREEMPT;
        preempt = 1;
    }
    if (exc_spsr_is_aarch32(spsr)) {
        err_guest_fatal(cur_vcpu, ERR_UNSUPPORTED_EXEC);
        console_puts("[EXC-A32] vm");
        util_putdec((u32)vm_of_vcpu(cur_vcpu)->vmid);
        console_puts(".v");
        util_putdec((u32)cur_vcpu->idx);
        console_puts(" unsupported aarch32 via lower-aarch64-irq SPSR=0x");
        console_puthex(spsr);
        console_puts(" ELR=0x");
        console_puthex(elr);
        console_puts("\n");
        return 1;
    }
    return preempt;
}

void el1_serror(struct vcpu *v) __attribute__((noreturn));
void el1_serror(struct vcpu *v)
{
    u64 esr, elr;

    if (!v)
        el2_unexpected(EXC_SLOT_LOWER_A64_SERROR);
    __asm__ volatile("mrs %0, esr_el2" : "=r"(esr));
    __asm__ volatile("mrs %0, elr_el2" : "=r"(elr));
    console_puts("[SERROR-from-EL1] ESR=");
    console_puthex(esr);
    console_puts(" ELR=");
    console_puthex(elr);
    console_puts("\n");
    guest_fault(v, esr);
}

void el1_a32_fault(struct vcpu *v, u32 slot) __attribute__((noreturn));
void el1_a32_fault(struct vcpu *v, u32 slot)
{
    struct exc_slot_policy pol = exc_slot_policy_get(slot, v != NULL);
    bool a32_via_a64_sync =
        v && slot == EXC_SLOT_LOWER_A64_SYNC && exc_spsr_is_aarch32(v->pstate);
    u64 esr = 0, far = 0, hpfar = 0;

    if (!v || pol.owner != EXC_OWNER_GUEST ||
        (pol.disp != EXC_DISP_GUEST_FAULT_UNSUP && !a32_via_a64_sync))
        el2_unexpected(slot);

    err_guest_fatal(v, ERR_UNSUPPORTED_EXEC);
    if (pol.has_esr)
        __asm__ volatile("mrs %0, esr_el2" : "=r"(esr));
    if (pol.has_far) {
        __asm__ volatile("mrs %0, far_el2" : "=r"(far));
        __asm__ volatile("mrs %0, hpfar_el2" : "=r"(hpfar));
    }

    console_puts("[EXC-A32] vm");
    util_putdec((u32)vm_of_vcpu(v)->vmid);
    console_puts(".v");
    util_putdec((u32)v->idx);
    console_puts(" unsupported aarch32 via ");
    console_puts(pol.name);
    console_puts(" SPSR=0x");
    console_puthex(v->pstate);
    console_puts(" ELR=0x");
    console_puthex(v->pc);
    if (pol.has_esr) {
        console_puts(" ESR=0x");
        console_puthex(esr);
    }
    if (pol.has_far) {
        console_puts(" FAR=0x");
        console_puthex(far);
        console_puts(" HPFAR=0x");
        console_puthex(hpfar);
    }
    console_puts("\n");
    vcpu_exit();
}

void el2_unexpected(u32 slot)
{
    struct exc_slot_policy pol = exc_slot_policy_get(slot, false);
    u64 esr = 0, elr, spsr;

    __asm__ volatile("mrs %0, elr_el2" : "=r"(elr));
    __asm__ volatile("mrs %0, spsr_el2" : "=r"(spsr));
    if (pol.has_esr)
        __asm__ volatile("mrs %0, esr_el2" : "=r"(esr));
    console_puts("\n[EXC] unexpected exception slot=");
    util_putdec(slot);
    console_puts(" (");
    console_puts(pol.name);
    console_puts(")\n");
    if (pol.has_esr) {
        console_puts("  ESR_EL2 = 0x");
        console_puthex(esr);
        console_puts("\n");
    }
    console_puts("  ELR_EL2 = 0x");
    console_puthex(elr);
    console_puts("  SPSR_EL2 = 0x");
    console_puthex(spsr);
    console_puts("\n");
    el2_backtrace_dump((u64)__builtin_frame_address(0), elr);
    console_puts("halting (WFI)\n");
    for (;;)
        __asm__ volatile("wfi");
}

/* Check for preemption before returning from a hypercall. */
void resume_or_preempt(struct vcpu *v)
{
    if (sched_frt_charge(v, false))
        v->slice_left = 0UL;
    if (v->slice_left == 0UL || vm_of_vcpu(v)->state != VM_RUNNING) {
        v->exit_reason = VCPU_PREEMPT;
        /* Account once at the common pump exit. */
        vcpu_exit();
    }
    trap_resume(v);
}

void guest_fault(struct vcpu *v, u64 esr) __attribute__((noreturn));
void guest_fault(struct vcpu *v, u64 esr)
{
    u64 far, hpfar;
    bool serror = (esr >> 26) == 0x2f;

    err_guest_fault(v, esr);
    if (!serror) {
        __asm__ volatile("mrs %0, far_el2" : "=r"(far));
        __asm__ volatile("mrs %0, hpfar_el2" : "=r"(hpfar));
    }
    console_puts("fault: ESR=0x");
    console_puthex(esr);
    /* An asynchronous SError has no associated FAR/HPFAR pair. */
    if (!serror) {
        console_puts(" FAR=0x");
        console_puthex(far);
        console_puts(" HPFAR=0x");
        console_puthex(hpfar);
    }
    console_puts(" pc=0x");
    console_puthex(v->pc);
    console_puts(" sp=0x");
    console_puthex(v->sp);
    console_puts(" x0=0x");
    console_puthex(v->gprs[0]);
    console_puts(" x1=0x");
    console_puthex(v->gprs[1]);
    console_puts(" x2=0x");
    console_puthex(v->gprs[2]);
    console_puts(" x3=0x");
    console_puthex(v->gprs[3]);
    console_puts("\n");
    vcpu_exit();
}

#define SMCCC_NOT_SUPPORTED (~0UL)

static void smccc_dispatch(struct vcpu *v) __attribute__((noreturn));
static void smccc_dispatch(struct vcpu *v)
{
    u64 fn = v->gprs[0];

    if (fn == 0x84000000UL) {  /* PSCI_VERSION */
        v->gprs[0] = 0x00010001UL;
    } else if (fn == 0xc4000003UL) {  /* CPU_ON */
        struct eshine_vm *tvm = vm_of_vcpu(v);
        u32 vi = (u32)(v->gprs[1] & 0xffUL);
        struct vcpu *tv = vm_vcpu_idx(tvm->vmid, vi);

        if (vi == 0UL || tv == NULL ||
            tvm->state != VM_RUNNING || tv->wait_state != 1UL) {
            v->gprs[0] = 0xfffffff6UL;
        } else {
            memset(tv->gprs, 0, sizeof(tv->gprs));
            vcpu_sysregs_reset(tv);
            vgic_vcpu_reset(tv);
            tv->pc = v->gprs[2];
            tv->sp = 0UL;
            tv->pstate = 0x3C5UL;
            tv->gprs[0] = v->gprs[3];
            tv->exit_reason = VCPU_EXIT;
            tv->vtimer_ctl = 0UL;
            tv->vtimer_cval = 0UL;
            tv->sp_el0 = 0UL;
            tv->tpidr_el1 = vi;
            tv->wait_reason = 0UL;
            tv->wait_state = 0UL;
            obs_vcpu_mark_ready(tvm->vmid, vi, true);
            v->gprs[0] = 0UL;
            sched_poke_cpu(vm_host_cpu(tvm->vmid, vi));
        }
    } else if (fn == 0x84000002UL) {  /* CPU_OFF */
        if (v->idx == 0UL) {
            v->gprs[0] = 0xfffffffdUL;
            resume_or_preempt(v);
        }
        v->wait_state = 1UL;
        v->wait_reason = 0UL;
        obs_vcpu_park(vm_of_vcpu(v)->vmid, v->idx);
        v->exit_reason = VCPU_WAIT;
        vcpu_exit();
    } else if (fn == 0x84000004UL) {  /* AFFINITY_INFO */
        struct eshine_vm *avm = vm_of_vcpu(v);
        u32 vi = (u32)(v->gprs[1] & 0xffUL);

        if (vi < vm_vcpu_count(avm->vmid))
            v->gprs[0] = 0UL;
        else
            v->gprs[0] = 0xfffffffdUL;
    } else if (fn == 0x84000008UL) {  /* SYSTEM_OFF */
        console_puts("vm");
        console_putc((char)('0' + vm_of_vcpu(v)->vmid));
        console_puts(": system off (psci)\n");
        err_system(v, false);
    } else if (fn == 0x84000009UL) {  /* SYSTEM_RESET */
        u32 rid = vm_of_vcpu(v)->vmid;

        console_puts("vm");
        console_putc((char)('0' + rid));
        console_puts(": system reset (psci)\n");
        err_system(v, true);
    } else if (fn == 0x84000010UL) {  /* PSCI_FEATURES */
        v->gprs[0] = SMCCC_NOT_SUPPORTED;
    } else if (fn == 0xc4000001UL) {  /* CPU_SUSPEND */
        v->gprs[0] = 0UL;
    } else {
        v->gprs[0] = SMCCC_NOT_SUPPORTED;
    }
    resume_or_preempt(v);
}

void el1_sync(struct vcpu *v) __attribute__((noreturn));
void el1_sync(struct vcpu *v)
{
    u64 esr, ec, imm;

    if (exc_spsr_is_aarch32(v->pstate))
        el1_a32_fault(v, EXC_SLOT_LOWER_A64_SYNC);

    __asm__ volatile("mrs %0, esr_el2" : "=r"(esr));
    ec = esr >> 26;
    imm = esr & 0xFFFF;

    if (ec == 0x16)
        vm_count_event(v, VM_TRAP_HVC);

    if (ec == 0x16 && imm == 1) {
        v->exit_reason = VCPU_EXIT;
        vcpu_exit();
    } else if (ec == 0x16 && imm == 2) {
        v->exit_reason = VCPU_YIELD;
        vcpu_exit();
    } else if (ec == 0x16 && imm == 4) {
        if (cur_vcpu == sched_console_owner) {
            sched_console_owner = NULL;
            console_puts("console -> host\n");
        }
        resume_or_preempt(v);
    } else if (ec == 0x16 && imm == 5) {
        v->gprs[0] = (v == sched_console_owner) ? 1UL : 0UL;
        resume_or_preempt(v);
    } else if (ec == 0x16 && imm == 6) {
        err_self_service(v);
    } else if (ec == 0x17 || (ec == 0x16 && imm == 0)) {
        if (ec == 0x17) {
            /* TSC saves the trapping SMC address. HVC already points past it. */
            v->pc += 4UL;
            if (imm != 0) {
                v->gprs[0] = SMCCC_NOT_SUPPORTED;
                resume_or_preempt(v);
            }
        }
        smccc_dispatch(v);
    } else if (ec == 0x18) {
        u32 iss = (u32)esr;
        u32 rt = (iss >> 5) & 0x1Fu;
        u32 op0 = (iss >> 20) & 0xFu;
        u32 op1 = (iss >> 14) & 0x7u;
        u32 op2 = (iss >> 17) & 0x7u;
        u32 crn = (iss >> 10) & 0xFu;
        u32 crm = (iss >> 1) & 0xFu;

        /* Route ICC_SGI1R_EL1 writes to the target vCPUs. */
        if ((iss & 1u) == 0u && op0 == 3u && op1 == 0u &&
            crn == 12u && crm == 11u && op2 == 5u) {
            struct eshine_vm *vm = vm_of_vcpu(v);
            u32 hits = vgic_sgi1r_write(&vm->vgic,
                                        rt == 31u ? 0UL : v->gprs[rt]);
            u32 f;

            for (f = 0; f < ESHINE_MAX_VCPUS; f++) {
                if ((hits >> f) & 1u)
                    sched_poke_cpu(vm_host_cpu(vm->vmid, f));
            }
            v->pc += 4UL;
            resume_or_preempt(v);
        }
        /* Keep MDSCR_EL1 private to the vCPU. */
        if (op0 == 2u && op1 == 0u && crn == 1u && crm == 3u && op2 == 2u) {
            if ((iss & 1u) || rt == 31u) {
                if (rt != 31u)
                    v->gprs[rt] = v->mdscr;
            } else {
                v->mdscr = v->gprs[rt];
            }
            v->pc += 4UL;
            resume_or_preempt(v);
        }
        if (cntp_sysreg_handle(v, iss)) {
            v->pc += 4UL;
            resume_or_preempt(v);
        }
        if ((op0 == 2u && op1 == 0u && crn <= 2u) ||
            (op0 == 3u && op1 == 3u && (crn == 9u || crn == 14u))) {
            if ((iss & 1u) && rt != 31u)
                v->gprs[rt] = 0UL;
            v->pc += 4UL;
            resume_or_preempt(v);
        }
        guest_fault(v, esr);
    } else if (ec == 0x24) {
        vm_count_event(v, VM_TRAP_MMIO);
        mmio_dispatch(v, esr);
    } else if (ec == 0x01 && (imm & 1) == 0) {
        /* WFI can leave a partial console line buffered indefinitely. */
        struct eshine_vm *pvm = vm_of_vcpu(v);
        u32 vn = vm_vcpu_count(pvm->vmid);
        u32 vi;
        int peers_parked = 1;

        for (vi = 0; vi < vn; vi++) {
            if (&pvm->vcpus[vi] != v && pvm->vcpus[vi].wait_state != 1UL) {
                peers_parked = 0;
                break;
            }
        }
        if (peers_parked && !vuart_rx_has_data(&pvm->vu)) {
            u64 now, freq;

            /* Arm the deadline under the same lock as the flush scan. */
            console_lock();
            if (pvm->vu.flush_at == 0) {
                __asm__ volatile("mrs %0, cntpct_el0" : "=r"(now));
                __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
                pvm->vu.flush_at = now + freq / 50UL;
            }
            console_unlock();
        }
        v->exit_reason = VCPU_WAIT;
        vcpu_exit();
    } else {
        guest_fault(v, esr);
    }
}
