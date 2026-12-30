/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include "utest.h"
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "kernel/include/types.h"
#include "arch/arm64/include/mm.h"
#include "hypervisor/kernel/include/psci.h"

void psci_lifecycle(void)
{
    const u64 ram_ipa = 0x40000000UL;
    const u64 ram_sz  = 0x02000000UL;
    const u64 entry   = 0x40001000UL;
    u32 vi = 99U;
    u32 st = VCPU_POWER_OFF;

    /* MPIDR decoding: Aff0 + optional U/RES1 bit 31 only. */
    CHECK(psci_mpidr_to_vcpu(0x0UL, 2U, &vi) && vi == 0U);
    CHECK(psci_mpidr_to_vcpu(0x1UL, 2U, &vi) && vi == 1U);
    CHECK(psci_mpidr_to_vcpu(0x80000000UL, 2U, &vi) && vi == 0U);
    CHECK(psci_mpidr_to_vcpu(0x80000001UL, 2U, &vi) && vi == 1U);
    CHECK(!psci_mpidr_to_vcpu(0x2UL, 2U, &vi));
    CHECK(!psci_mpidr_to_vcpu(0x8000000fUL, 2U, &vi));
    CHECK(!psci_mpidr_to_vcpu(0x100UL, 2U, &vi));
    CHECK(!psci_mpidr_to_vcpu(0x40000000UL, 2U, &vi));
    CHECK(!psci_mpidr_to_vcpu(0x100000000UL, 2U, &vi));

    /* Entry address bounds and 4-byte alignment checks. */
    CHECK(psci_entry_valid(ram_ipa, ram_ipa, ram_sz));
    CHECK(psci_entry_valid(ram_ipa + ram_sz - 4UL, ram_ipa, ram_sz));
    CHECK(!psci_entry_valid(0UL, ram_ipa, ram_sz));
    CHECK(!psci_entry_valid(entry + 1UL, ram_ipa, ram_sz));
    CHECK(!psci_entry_valid(entry + 2UL, ram_ipa, ram_sz));
    CHECK(!psci_entry_valid(entry + 3UL, ram_ipa, ram_sz));
    CHECK(!psci_entry_valid(ram_ipa - 4UL, ram_ipa, ram_sz));
    CHECK(!psci_entry_valid(ram_ipa + ram_sz, ram_ipa, ram_sz));
    CHECK(!psci_entry_valid(ram_ipa + ram_sz - 2UL, ram_ipa, ram_sz));
    CHECK(!psci_entry_valid(~0UL - 3UL, ram_ipa, ram_sz));

    /* Full OFF -> ON_PENDING -> ON -> OFF -> re-ON cycle. */
    CHECK(psci_power_to_aff(st) == PSCI_AFF_OFF);
    CHECK(!psci_vcpu_can_wake_wfi(st));
    CHECK(!psci_cpu_off_allowed(1U, st));
    CHECK(psci_cpu_on_begin(&st, true, false, 0UL, ram_ipa, ram_sz) == PSCI_RET_INVALID_ADDRESS);
    CHECK(st == VCPU_POWER_OFF);
    CHECK(psci_cpu_on_begin(&st, false, false, entry, ram_ipa, ram_sz) == PSCI_RET_DENIED);
    CHECK(st == VCPU_POWER_OFF);
    CHECK(psci_cpu_on_begin(&st, true, true, entry, ram_ipa, ram_sz) == PSCI_RET_DENIED);
    CHECK(st == VCPU_POWER_OFF);

    CHECK(psci_cpu_on_begin(&st, true, false, entry, ram_ipa, ram_sz) == PSCI_RET_SUCCESS);
    CHECK(st == VCPU_POWER_ON_PENDING);
    CHECK(psci_power_to_aff(st) == PSCI_AFF_ON_PENDING);
    CHECK(!psci_vcpu_can_wake_wfi(st));
    CHECK(psci_cpu_on_begin(&st, true, false, entry, ram_ipa, ram_sz) == PSCI_RET_ON_PENDING);
    CHECK(!psci_cpu_off_allowed(1U, st));

    CHECK(psci_cpu_on_publish(&st));
    CHECK(st == VCPU_POWER_ON);
    CHECK(!psci_cpu_on_publish(&st));
    CHECK(psci_power_to_aff(st) == PSCI_AFF_ON);
    CHECK(psci_vcpu_can_wake_wfi(st));
    CHECK(psci_cpu_on_begin(&st, true, true, entry, ram_ipa, ram_sz) == PSCI_RET_ALREADY_ON);
    CHECK(!psci_cpu_off_allowed(0U, st));
    CHECK(psci_cpu_off_allowed(1U, st));

    psci_cpu_off_publish(&st);
    CHECK(st == VCPU_POWER_OFF);
    CHECK(psci_cpu_on_begin(&st, true, false, entry, ram_ipa, ram_sz) == PSCI_RET_SUCCESS);
    CHECK(st == VCPU_POWER_ON_PENDING);

    /* PSCI_FEATURES matrix. */
    CHECK(psci_is_supported_fn(PSCI_FN_VERSION));
    CHECK(psci_is_supported_fn(PSCI_FN_CPU_ON_32));
    CHECK(psci_is_supported_fn(PSCI_FN_CPU_ON_64));
    CHECK(psci_is_supported_fn(PSCI_FN_CPU_OFF));
    CHECK(psci_is_supported_fn(PSCI_FN_AFFINITY_INFO_32));
    CHECK(psci_is_supported_fn(PSCI_FN_AFFINITY_INFO_64));
    CHECK(psci_is_supported_fn(PSCI_FN_SYSTEM_OFF));
    CHECK(psci_is_supported_fn(PSCI_FN_SYSTEM_RESET));
    CHECK(psci_is_supported_fn(PSCI_FN_FEATURES));
    CHECK(psci_is_supported_fn(PSCI_FN_CPU_SUSPEND_32));
    CHECK(psci_is_supported_fn(PSCI_FN_CPU_SUSPEND_64));
    CHECK(!psci_is_supported_fn(0x84000099UL));
    CHECK(!psci_is_supported_fn(0UL));
}
