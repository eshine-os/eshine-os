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
#include "hypervisor/kernel/include/resource_policy.h"

void resource_policy_contract(void)
{
    const struct res_ext_desc *d;
    struct vm_space sp = { 0 };
    struct stage2_pool_info pool = { 0 };
    struct mem_region ok_mem = { 0x40000000ULL, 0x41000000ULL, 0x00200000ULL, S2_ATTR_NORMAL };
    struct mem_region bad_reboot = { 0x40000000ULL, 0x40800000ULL, 0x00200000ULL, S2_ATTR_NORMAL };

    /* Extension policy matrix. */
    d = res_ext_policy_of(RES_EXT_FPSIMD);
    CHECK(d && d->policy == RES_POLICY_SUPPORTED_CTXSW && d->scrub_on_retire);
    d = res_ext_policy_of(RES_EXT_DEBUG);
    CHECK(d && d->policy == RES_POLICY_VIRTUALIZED && d->mdcr_mask == MDCR_EL2_TDA &&
          d->scrub_on_retire);
    d = res_ext_policy_of(RES_EXT_PMU);
    CHECK(d && d->policy == RES_POLICY_UNTRAPPED_INERT && d->mdcr_mask == 0UL);
    d = res_ext_policy_of(RES_EXT_SVE);
    CHECK(d && d->policy == RES_POLICY_DISABLED_TRAPPED && d->cptr_mask == CPTR_EL2_TZ);
    d = res_ext_policy_of(RES_EXT_TRACE);
    CHECK(d && d->policy == RES_POLICY_DISABLED_TRAPPED && d->cptr_mask == CPTR_EL2_TTA);
    CHECK(res_ext_policy_of(RES_EXT_COUNT) == NULL);

    /* Trap register contract. */
    CHECK(CPTR_EL2_GUEST == 0x001033FFUL);
    CHECK(MDCR_EL2_GUEST == MDCR_EL2_TDA);
    CHECK(res_trap_config_valid(CPTR_EL2_GUEST, MDCR_EL2_GUEST));
    CHECK(res_trap_config_valid(CPTR_EL2_GUEST, MDCR_EL2_GUEST_STRICT_PMU));
    CHECK(!res_trap_config_valid(CPTR_EL2_GUEST & ~CPTR_EL2_TZ, MDCR_EL2_GUEST));
    CHECK(!res_trap_config_valid(CPTR_EL2_GUEST & ~CPTR_EL2_TTA, MDCR_EL2_GUEST));
    CHECK(!res_trap_config_valid(CPTR_EL2_GUEST | CPTR_EL2_TFP, MDCR_EL2_GUEST));
    CHECK(!res_trap_config_valid(CPTR_EL2_GUEST | CPTR_EL2_TCPAC, MDCR_EL2_GUEST));
    CHECK(!res_trap_config_valid(CPTR_EL2_GUEST, MDCR_EL2_GUEST & ~MDCR_EL2_TDA));
    CHECK(!res_trap_config_valid(CPTR_EL2_GUEST, MDCR_EL2_GUEST | 1UL));

    /* Memory sanitization and retention classification matrix. */
    CHECK(res_mem_action_for(RES_MEM_PRIVATE_RAM_INPLACE, RES_XFER_SAME_DOMAIN_REBOOT) ==
          RES_ACT_RETAIN_IMAGE_SCRUB_STATE);
    CHECK(res_mem_action_for(RES_MEM_PRIVATE_RAM_INPLACE, RES_XFER_DIFF_OWNER_REUSE) ==
          RES_ACT_SCRUB_FULL_BEFORE_HANDOFF);
    CHECK(res_mem_action_for(RES_MEM_PRIVATE_RAM_INPLACE, RES_XFER_ACL_REVOKE_OR_PEER_EXIT) ==
          RES_ACT_RETAIN_IMAGE_SCRUB_STATE);
    CHECK(res_mem_action_for(RES_MEM_PRIVATE_RAM_INPLACE, RES_XFER_DIAG_READ) ==
          RES_ACT_INVALID);

    CHECK(res_mem_action_for(RES_MEM_PRIVATE_RAM_RELOADABLE, RES_XFER_SAME_DOMAIN_REBOOT) ==
          RES_ACT_RELOAD_SOURCE_SCRUB_STATE);
    CHECK(res_mem_action_for(RES_MEM_PRIVATE_RAM_RELOADABLE, RES_XFER_DIFF_OWNER_REUSE) ==
          RES_ACT_SCRUB_FULL_BEFORE_HANDOFF);
    CHECK(res_mem_action_for(RES_MEM_PRIVATE_RAM_RELOADABLE, RES_XFER_ACL_REVOKE_OR_PEER_EXIT) ==
          RES_ACT_SCRUB_FULL_BEFORE_HANDOFF);
    CHECK(res_mem_action_for(RES_MEM_PRIVATE_RAM_RELOADABLE, RES_XFER_DIAG_READ) ==
          RES_ACT_INVALID);

    CHECK(res_mem_action_for(RES_MEM_EXPLICIT_SHARED, RES_XFER_SAME_DOMAIN_REBOOT) ==
          RES_ACT_RETAIN_UNMAP_ONLY);
    CHECK(res_mem_action_for(RES_MEM_EXPLICIT_SHARED, RES_XFER_DIFF_OWNER_REUSE) ==
          RES_ACT_SCRUB_FULL_BEFORE_HANDOFF);
    CHECK(res_mem_action_for(RES_MEM_EXPLICIT_SHARED, RES_XFER_ACL_REVOKE_OR_PEER_EXIT) ==
          RES_ACT_RETAIN_UNMAP_ONLY);
    CHECK(res_mem_action_for(RES_MEM_EXPLICIT_SHARED, RES_XFER_DIAG_READ) ==
          RES_ACT_INVALID);

    CHECK(res_mem_action_for(RES_MEM_RETAINED_DIAG, RES_XFER_SAME_DOMAIN_REBOOT) ==
          RES_ACT_RETAIN_PERSISTENT);
    CHECK(res_mem_action_for(RES_MEM_RETAINED_DIAG, RES_XFER_DIFF_OWNER_REUSE) ==
          RES_ACT_RETAIN_PERSISTENT);
    CHECK(res_mem_action_for(RES_MEM_RETAINED_DIAG, RES_XFER_ACL_REVOKE_OR_PEER_EXIT) ==
          RES_ACT_RETAIN_PERSISTENT);
    CHECK(res_mem_action_for(RES_MEM_RETAINED_DIAG, RES_XFER_DIAG_READ) ==
          RES_ACT_RETAIN_PERSISTENT);
    CHECK(res_mem_action_for(RES_MEM_CLASS_COUNT, RES_XFER_DIAG_READ) == RES_ACT_INVALID);
    CHECK(res_mem_action_for(RES_MEM_RETAINED_DIAG, RES_XFER_COUNT) == RES_ACT_INVALID);

    CHECK(!res_mem_may_wipe_on_retire(RES_MEM_PRIVATE_RAM_INPLACE, RES_XFER_SAME_DOMAIN_REBOOT));
    CHECK(res_mem_may_wipe_on_retire(RES_MEM_PRIVATE_RAM_INPLACE, RES_XFER_DIFF_OWNER_REUSE));
    CHECK(res_mem_may_wipe_on_retire(RES_MEM_PRIVATE_RAM_RELOADABLE,
                                     RES_XFER_ACL_REVOKE_OR_PEER_EXIT));
    CHECK(!res_mem_may_wipe_on_retire(RES_MEM_EXPLICIT_SHARED, RES_XFER_ACL_REVOKE_OR_PEER_EXIT));
    CHECK(!res_mem_may_wipe_on_retire(RES_MEM_RETAINED_DIAG, RES_XFER_DIFF_OWNER_REUSE));

    CHECK(!res_mem_must_preserve(RES_MEM_PRIVATE_RAM_INPLACE));
    CHECK(!res_mem_must_preserve(RES_MEM_PRIVATE_RAM_RELOADABLE));
    CHECK(res_mem_must_preserve(RES_MEM_EXPLICIT_SHARED));
    CHECK(res_mem_must_preserve(RES_MEM_RETAINED_DIAG));

    /* Overflow-safe disjointness check. */
    CHECK(res_range_disjoint(0x1000ULL, 0x1000ULL, 0x2000ULL, 0x1000ULL));
    CHECK(!res_range_disjoint(0x1000ULL, 0x1001ULL, 0x2000ULL, 0x1000ULL));
    CHECK(res_range_disjoint(0x1000ULL, 0ULL, 0x1000ULL, 0x1000ULL));
    CHECK(!res_range_disjoint(~0ULL - 0x10ULL, 0x20ULL, 0x10ULL, 0x10ULL));

    /* Stage-2 pool scrub on destroy and .reboot_record exclusion. */
    CHECK(stage2_build_ipa(&sp, 1, 32, &ok_mem, 1, NULL, 0) == 0);
    CHECK(stage2_walk(&sp, ok_mem.ipa) != 0ULL);
    stage2_destroy(&sp);
    stage2_pool_stats(&pool);
    CHECK(pool.used == 0U);
    CHECK(stage2_walk(&sp, ok_mem.ipa) == 0ULL);
    CHECK(stage2_build_ipa(&sp, 1, 32, &bad_reboot, 1, NULL, 0) == -1);
}
