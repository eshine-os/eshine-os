/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "kernel/include/err_handler.h"
#include "kernel/include/console.h"
#include "kernel/include/reboot_record.h"
#include "kernel/include/vm_internal.h"
#include "drivers/include/vwdg.h"
#include "../../guest/lifecycle.h"

#define MAX_REBOOTS 3U

/* Slot lock protects the budget and first fatal syndrome until last exit. */
static struct {
    u32 count;
    bool fatal, timeout;
    enum err_class fault;
} policy[ESHINE_MAX_VMS];

static enum err_class classify(u64 esr)
{
    switch (esr >> 26) {
    case 0: return ERR_UNDEF;
    case 0x20:
    case 0x24: return ERR_MEM_S2;
    case 0x18: return ERR_SYSREG;
    case 0x2f: return ERR_SERROR;
    default: return ERR_INTERNAL;
    }
}

void err_system(struct vcpu *v, bool reboot)
{
    v->exit_reason = reboot ? VCPU_RESET : VCPU_EXIT;
    vcpu_exit();
}

/* HVC #6 arrives through the unhandled-trap hook. Never index by x1. */
static void self_service(struct vcpu *v, u32 id)
{
    u64 op = v->gprs[0];

    v->gprs[0] = ~0UL;
    if (v == cur_vcpu && v->gprs[1] == id) {
        switch (op) {
        case VM_SELF_SHUTDOWN: err_system(v, false);
        case VM_SELF_REBOOT: err_system(v, true);
        case VM_SELF_PAUSE:
            v->gprs[0] = 0;
            v->exit_reason = VCPU_YIELD;
            vcpu_exit();
        case VM_SELF_FEED:
            if (vwdg_feed(id))
                v->gprs[0] = 0;
            break;
        }
    }
    if (v->gprs[0] == ~0UL)
        console_puts("self service denied\n");
    resume_or_preempt(v);
}

static enum err_action guest_action(struct vcpu *v, u64 esr)
{
    if ((esr >> 26) == 0x16 && (esr & 0xffff) == 6)
        return ACTION_LOG_ONLY;
    /* Only reflect a lower-EL AArch64 data abort into a live EL1 vector. */
    if ((esr >> 26) == 0x24 && !(v->pstate & 0x1f) && v->slice_left)
        return ACTION_INJECT_ABORT;
    return ACTION_HALT_DEAD;
}

void err_guest_fault(struct vcpu *v, u64 esr)
{
    u32 id = vm_of_vcpu(v)->vmid;
    enum err_class fault = classify(esr);
    u64 flags, vector;

    switch (guest_action(v, esr)) {
    case ACTION_LOG_ONLY:
        self_service(v, id);
        break;
    case ACTION_INJECT_ABORT:
        __asm__ volatile("mrs %0, vbar_el1" : "=r"(vector));
        if (vector && vm_table[id].state == VM_RUNNING) {
            /* Synchronous external abort, FAR invalid. Enter EL1h masked. */
            __asm__ volatile("msr elr_el1, %0; msr spsr_el1, %1; msr esr_el1, %2"
                             :: "r"(v->pc), "r"(v->pstate),
                                "r"(0x92000410UL | (esr & 0x40)) : "memory");
            v->pc = vector + 0x400;
            v->pstate = 0x3c5;
            trap_resume(v);
        }
        break;
    default:
        break;
    }
    flags = vm_slot_lock(id);
    if (!policy[id].fatal || fault == ERR_INTERNAL)
        policy[id].fault = fault;
    policy[id].fatal = true;
    vm_slot_unlock(id, flags);
    v->exit_reason = VCPU_FAULT;
}

bool err_timeout_locked(u32 id)
{
    if (!vm_transition(&vm_table[id], VM_TEARDOWN))
        return false;
    policy[id].timeout = true;
    vm_life[id].reserved = true;
    vm_life[id].reason = VCPU_RESET;
    return !vm_life[id].active;
}

void err_clear_budget_locked(u32 id)
{
    policy[id].count = 0;
}

/* Called only after the slot has drained and its translations are gone. */
u64 err_drain_locked(u32 id, u64 reason)
{
    enum err_action action = ACTION_HALT_DEAD;
    enum err_class cause;

    vwdg_disarm_locked(id);
    if (policy[id].fatal) {
        cause = policy[id].fault;
        reason = VCPU_FAULT;
    } else if (reason == HOST_RESET) {
        /* A host request neither spends nor replenishes the guest budget. */
        cause = ERR_HOST_RESET;
    } else if (reason == VCPU_RESET) {
        cause = policy[id].timeout ? ERR_VWDG_TIMEOUT : ERR_REBOOT;
        if (policy[id].count < MAX_REBOOTS)
            action = ACTION_AUTO_REBOOT;
    } else if (reason == VCPU_YIELD) {
        return reason;
    } else {
        cause = reason == VCPU_FAULT ? ERR_INTERNAL : ERR_SHUTDOWN;
    }
    policy[id].fatal = policy[id].timeout = false;
    if (action == ACTION_AUTO_REBOOT)
        policy[id].count++;
    else if (reason == VCPU_RESET)
        reason = VCPU_FAULT;
    reboot_record_save(id, cause, policy[id].count);
    return reason;
}
