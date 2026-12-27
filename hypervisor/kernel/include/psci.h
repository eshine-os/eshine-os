/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
/*
 * Pure C11 PSCI vCPU power state machine and ABI helpers (Arm DEN0022D).
 * Shared between EL2 (exceptions.c, vm_sched.c, vm_life.c, shell.c) and
 * host unit tests (tests/unit/main.c).
 *
 * Distinct per-vCPU states (power state is orthogonal to WFI wait_state):
 *   State       Condition
 *   ----------  --------------------------------------------------------
 *   OFF         psci_state == VCPU_POWER_OFF
 *   ON_PENDING  psci_state == VCPU_POWER_ON_PENDING
 *   ON          psci_state == VCPU_POWER_ON && wait_state == 0
 *   WFI         psci_state == VCPU_POWER_ON && wait_state != 0
 *
 * Allowed transitions and single publication point (all under vm_slot_lock):
 *   - VM create / reset (slot reserved, active == 0):
 *       vcpu[0]  -> VCPU_POWER_ON,  wait_state = 0
 *       vcpu[1+] -> VCPU_POWER_OFF, wait_state = 0
 *   - CPU_ON (caller on any online vCPU of the same VM):
 *       under vm_slot_lock: validate MPIDR, entry address, VM running,
 *       target power state, and !active; publish OFF -> ON_PENDING and
 *       store psci_entry / psci_ctx_id; poke target pCPU after unlock.
 *   - Target pCPU admission (pump_run_vcpu):
 *       initialize clean vCPU registers/sysregs/vGIC from psci_entry and
 *       psci_ctx_id, then under vm_slot_lock execute the single publication
 *       ON_PENDING -> ON.
 *   - CPU_OFF (secondary vCPU only; vcpu[0] returns DENIED):
 *       exit with VCPU_OFF (never VCPU_WAIT / wait_state = 1), scrub vGIC,
 *       vtimer, and wait_state, then under vm_slot_lock atomically publish
 *       ON -> OFF together with clearing l->active.
 *   - Pending interrupts / vtimer / console RX:
 *       may wake only VCPU_POWER_ON vCPUs in WFI; OFF and ON_PENDING vCPUs
 *       are never woken by interrupts, timers, or console input.
 */
#ifndef ESHINE_PSCI_H
#define ESHINE_PSCI_H

#include <stdbool.h>
#include "kernel/include/types.h"

/* Per-vCPU PSCI power states (orthogonal to vcpu.wait_state). */
enum vcpu_power_state {
    VCPU_POWER_OFF        = 0u,
    VCPU_POWER_ON_PENDING = 1u,
    VCPU_POWER_ON         = 2u,
};

/* PSCI v1.1 function IDs (SMC32 / SMC64 calling convention). */
#define PSCI_FN_VERSION          0x84000000UL
#define PSCI_VERSION_1_1         0x00010001UL
#define PSCI_FN_CPU_SUSPEND_32   0x84000001UL
#define PSCI_FN_CPU_SUSPEND_64   0xc4000001UL
#define PSCI_FN_CPU_OFF          0x84000002UL
#define PSCI_FN_CPU_ON_32        0x84000003UL
#define PSCI_FN_CPU_ON_64        0xc4000003UL
#define PSCI_FN_AFFINITY_INFO_32 0x84000004UL
#define PSCI_FN_AFFINITY_INFO_64 0xc4000004UL
#define PSCI_FN_SYSTEM_OFF       0x84000008UL
#define PSCI_FN_SYSTEM_RESET     0x84000009UL
#define PSCI_FN_FEATURES         0x84000010UL

/*
 * Return codes use 32-bit unsigned encoding (matches Gate 47 expecting
 * 4294967293 == 0xfffffffd for DENIED and Linux (int)ret compatibility).
 */
#define PSCI_RET_SUCCESS         0UL
#define PSCI_RET_NOT_SUPPORTED   (~0UL)
#define PSCI_RET_INVALID_PARAMS  0xfffffffeUL /* -2 */
#define PSCI_RET_DENIED          0xfffffffdUL /* -3 */
#define PSCI_RET_ALREADY_ON      0xfffffffcUL /* -4 */
#define PSCI_RET_ON_PENDING      0xfffffffbUL /* -5 */
#define PSCI_RET_INVALID_ADDRESS 0xfffffff7UL /* -9 */

/* AFFINITY_INFO return states. */
#define PSCI_AFF_ON              0UL
#define PSCI_AFF_OFF             1UL
#define PSCI_AFF_ON_PENDING      2UL

/*
 * MPIDR affinity encoding for guest vCPUs: Aff0 = vCPU index, optional U/RES1
 * bit 31 (0x80000000), all other affinity and reserved bits must be zero.
 */
#define PSCI_MPIDR_VALID_MASK    0x800000ffUL

static inline bool psci_mpidr_to_vcpu(u64 mpidr, u32 n_vcpu, u32 *out_vi)
{
    u32 vi;

    if ((mpidr & ~PSCI_MPIDR_VALID_MASK) != 0UL)
        return false;
    vi = (u32)(mpidr & 0xffUL);
    if (vi >= n_vcpu)
        return false;
    if (out_vi)
        *out_vi = vi;
    return true;
}

static inline bool psci_entry_valid(u64 entry, u64 ram_ipa, u64 ram_size)
{
    if (entry == 0UL || (entry & 3UL) != 0UL)
        return false;
    if (ram_size < 4UL || entry < ram_ipa)
        return false;
    return (entry - ram_ipa) <= (ram_size - 4UL);
}

static inline u64 psci_power_to_aff(u32 state)
{
    if (state == VCPU_POWER_ON)
        return PSCI_AFF_ON;
    if (state == VCPU_POWER_ON_PENDING)
        return PSCI_AFF_ON_PENDING;
    return PSCI_AFF_OFF;
}

static inline bool psci_is_supported_fn(u64 fn)
{
    switch (fn) {
    case PSCI_FN_VERSION:
    case PSCI_FN_CPU_SUSPEND_32:
    case PSCI_FN_CPU_SUSPEND_64:
    case PSCI_FN_CPU_OFF:
    case PSCI_FN_CPU_ON_32:
    case PSCI_FN_CPU_ON_64:
    case PSCI_FN_AFFINITY_INFO_32:
    case PSCI_FN_AFFINITY_INFO_64:
    case PSCI_FN_SYSTEM_OFF:
    case PSCI_FN_SYSTEM_RESET:
    case PSCI_FN_FEATURES:
        return true;
    default:
        return false;
    }
}

static inline bool psci_vcpu_can_wake_wfi(u32 state)
{
    return state == VCPU_POWER_ON;
}

/*
 * Begin a CPU_ON transition under vm_slot_lock. Caller must already have
 * validated MPIDR via psci_mpidr_to_vcpu(). Entry address is checked before
 * state queries so invalid addresses always fail deterministically, while
 * valid repeated requests report ALREADY_ON / ON_PENDING consistently.
 */
static inline u64 psci_cpu_on_begin(u32 *target_state, bool vm_running,
                                    bool target_active, u64 entry,
                                    u64 ram_ipa, u64 ram_size)
{
    if (!psci_entry_valid(entry, ram_ipa, ram_size))
        return PSCI_RET_INVALID_ADDRESS;
    if (!vm_running)
        return PSCI_RET_DENIED;
    if (*target_state == VCPU_POWER_ON)
        return PSCI_RET_ALREADY_ON;
    if (*target_state == VCPU_POWER_ON_PENDING)
        return PSCI_RET_ON_PENDING;
    if (target_active || *target_state != VCPU_POWER_OFF)
        return PSCI_RET_DENIED;
    *target_state = VCPU_POWER_ON_PENDING;
    return PSCI_RET_SUCCESS;
}

/* Single publication point for ON_PENDING -> ON (caller holds vm_slot_lock). */
static inline bool psci_cpu_on_publish(u32 *target_state)
{
    if (*target_state != VCPU_POWER_ON_PENDING)
        return false;
    *target_state = VCPU_POWER_ON;
    return true;
}

static inline bool psci_cpu_off_allowed(u32 vcpu_idx, u32 state)
{
    return vcpu_idx != 0u && state == VCPU_POWER_ON;
}

/* Single publication point for ON -> OFF (caller holds vm_slot_lock). */
static inline void psci_cpu_off_publish(u32 *state)
{
    *state = VCPU_POWER_OFF;
}

#endif /* ESHINE_PSCI_H */
