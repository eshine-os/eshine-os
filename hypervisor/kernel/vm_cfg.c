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

/*
 * Compile-time domain descriptors and static boundary invariants.
 * All guest placement, core masks, MMIO IPA ranges, and XVM eligibility
 * are fixed in read-only data with zero dynamic allocation.
 */
#define VM_PAGE_SIZE            0x1000UL
#define VM_BLOCK_SIZE           0x200000UL
#define VM_HOST_CPU_MASK        ((1U << VM_HOST_CPUS) - 1U)
#define VM_GICD_SIZE            0x10000UL
#define VM_GICR_SIZE(nv)        ((nv) > 1U ? 0x40000UL : 0x20000UL)
#define VM_VIRTIO_SIZE          0x1000UL
#define VM_XVM_ACL_DEFAULT_DENY 0U

#define VM_ALIGNED(v, a)        (((v) & ((a) - 1UL)) == 0UL)
#define VM_RANGES_DISJOINT(a0, s0, a1, s1) \
    (((a0) + (s0) <= (a1)) || ((a1) + (s1) <= (a0)))
#define VM_IN_WINDOW(a, s, lo, hi) \
    ((a) >= (lo) && (s) != 0UL && (a) <= (hi) && (s) <= (hi) - (a))

/* Single source of truth for the static 3-domain table. */
#define VM0_RAM_IPA             PLAT_GUEST_RAM_IPA
#define VM0_RAM_PA              PLAT_VM0_RAM_PA
#define VM0_RAM_SIZE            PLAT_VM0_RAM_SIZE
#define VM0_ENTRY               PLAT_GUEST_RAM_IPA
#define VM0_NVCPU               2U
#define VM0_CPU0                0U
#define VM0_CPU1                3U
#define VM0_CPU_MASK            ((1U << VM0_CPU0) | (1U << VM0_CPU1))
#define VM0_DTB_OFF             0xF00000UL
#define VM0_XVM_ELIGIBLE        1U
#define VM0_XVM_DEFAULT_ALLOW   1U
#define VM0_HAS_VNET            1U

#define VM1_RAM_IPA             PLAT_GUEST_RAM_IPA
#define VM1_RAM_PA              PLAT_VM1_RAM_PA
#define VM1_RAM_SIZE            PLAT_VM1_RAM_SIZE
#define VM1_ENTRY               PLAT_GUEST_RAM_IPA
#define VM1_NVCPU               1U
#define VM1_CPU0                0U
#define VM1_CPU1                0U
#define VM1_CPU_MASK            (1U << VM1_CPU0)
#define VM1_DTB_OFF             0xF00000UL
#define VM1_XVM_ELIGIBLE        1U
#define VM1_XVM_DEFAULT_ALLOW   1U
#define VM1_HAS_VNET            0U

#define VM2_RAM_IPA             PLAT_GUEST_RAM_IPA
#define VM2_RAM_PA              PLAT_VM2_RAM_PA
#define VM2_RAM_SIZE            PLAT_VM2_RAM_SIZE
#define VM2_ENTRY               (PLAT_GUEST_RAM_IPA + 0x80000UL)
#define VM2_NVCPU               2U
#define VM2_CPU0                1U
#define VM2_CPU1                2U
#define VM2_CPU_MASK            ((1U << VM2_CPU0) | (1U << VM2_CPU1))
#define VM2_DTB_OFF             0x7F00000UL
#define VM2_XVM_ELIGIBLE        VM_XVM_ACL_DEFAULT_DENY
#define VM2_XVM_DEFAULT_ALLOW   VM_XVM_ACL_DEFAULT_DENY
#define VM2_HAS_VNET            1U

/* Static validation of per-domain alignment, IPA/PA bounds, core masks, and ACLs. */
#define VM_STATIC_CHECK_DOMAIN(id, ram_ipa, ram_pa, ram_sz, entry, nv, mask, \
                               c0, c1, dtb_off, xvm_elig, xvm_def) \
    _Static_assert(VM_ALIGNED((ram_ipa), VM_PAGE_SIZE) && \
                   VM_ALIGNED((ram_pa), VM_PAGE_SIZE) && \
                   VM_ALIGNED((ram_sz), VM_PAGE_SIZE) && \
                   VM_ALIGNED((ram_ipa), VM_BLOCK_SIZE) && \
                   VM_ALIGNED((ram_pa), VM_BLOCK_SIZE) && \
                   VM_ALIGNED((ram_sz), VM_BLOCK_SIZE), \
                   "VM" #id " RAM IPA/PA/size must be 4KB and 2MB aligned"); \
    _Static_assert(VM_IN_WINDOW((ram_ipa), (ram_sz), \
                                PLAT_GUEST_RAM_IPA, PLAT_GUEST_RAM_IPA_END), \
                   "VM" #id " RAM IPA out of guest RAM window"); \
    _Static_assert(VM_IN_WINDOW((ram_pa), (ram_sz), \
                                PLAT_RAM_BASE, PLAT_RAM_BASE + PLAT_RAM_SIZE), \
                   "VM" #id " RAM PA out of host RAM window"); \
    _Static_assert((entry) >= (ram_ipa) && (entry) < (ram_ipa) + (ram_sz) && \
                   (((entry) & 3UL) == 0UL), \
                   "VM" #id " entry must lie inside guest RAM and be 4-byte aligned"); \
    _Static_assert(VM_ALIGNED((dtb_off), VM_PAGE_SIZE) && \
                   (dtb_off) <= (ram_sz) && \
                   VM_DTB_BUDGET <= (ram_sz) - (dtb_off), \
                   "VM" #id " DTB offset must be page-aligned and fit in RAM"); \
    _Static_assert((nv) >= 1U && (nv) <= ESHINE_MAX_VCPUS, \
                   "VM" #id " vCPU count out of range"); \
    _Static_assert((mask) != 0U && ((mask) & ~VM_HOST_CPU_MASK) == 0U && \
                   (c0) < VM_HOST_CPUS && \
                   (((nv) == 1U && (mask) == (1U << (c0))) || \
                    ((nv) == 2U && (c1) < VM_HOST_CPUS && (c0) != (c1) && \
                     (mask) == ((1U << (c0)) | (1U << (c1))))), \
                   "VM" #id " core mask must match distinct valid host CPUs"); \
    _Static_assert((xvm_def) == VM_XVM_ACL_DEFAULT_DENY || (xvm_elig) != 0U, \
                   "VM" #id " XVM default allow requires explicit eligibility"); \
    _Static_assert((xvm_elig) == 0U || \
                   VM_RANGES_DISJOINT((ram_ipa), (ram_sz), \
                                      PLAT_XVM_SHM_IPA, PLAT_XVM_SHM_SIZE), \
                   "VM" #id " RAM IPA overlaps XVM shared window")

VM_STATIC_CHECK_DOMAIN(0, VM0_RAM_IPA, VM0_RAM_PA, VM0_RAM_SIZE, VM0_ENTRY,
                       VM0_NVCPU, VM0_CPU_MASK, VM0_CPU0, VM0_CPU1,
                       VM0_DTB_OFF, VM0_XVM_ELIGIBLE, VM0_XVM_DEFAULT_ALLOW);
VM_STATIC_CHECK_DOMAIN(1, VM1_RAM_IPA, VM1_RAM_PA, VM1_RAM_SIZE, VM1_ENTRY,
                       VM1_NVCPU, VM1_CPU_MASK, VM1_CPU0, VM1_CPU1,
                       VM1_DTB_OFF, VM1_XVM_ELIGIBLE, VM1_XVM_DEFAULT_ALLOW);
VM_STATIC_CHECK_DOMAIN(2, VM2_RAM_IPA, VM2_RAM_PA, VM2_RAM_SIZE, VM2_ENTRY,
                       VM2_NVCPU, VM2_CPU_MASK, VM2_CPU0, VM2_CPU1,
                       VM2_DTB_OFF, VM2_XVM_ELIGIBLE, VM2_XVM_DEFAULT_ALLOW);

/* XVM ACL default-deny invariant for non-participating domains. */
_Static_assert(VM2_XVM_ELIGIBLE == VM_XVM_ACL_DEFAULT_DENY &&
               VM2_XVM_DEFAULT_ALLOW == VM_XVM_ACL_DEFAULT_DENY,
               "VM2 must default-deny XVM ACL");

/* Physical backing ranges across all domains and XVM must be disjoint. */
_Static_assert(VM_RANGES_DISJOINT(VM0_RAM_PA, VM0_RAM_SIZE, VM1_RAM_PA, VM1_RAM_SIZE) &&
               VM_RANGES_DISJOINT(VM0_RAM_PA, VM0_RAM_SIZE, VM2_RAM_PA, VM2_RAM_SIZE) &&
               VM_RANGES_DISJOINT(VM1_RAM_PA, VM1_RAM_SIZE, VM2_RAM_PA, VM2_RAM_SIZE) &&
               VM_RANGES_DISJOINT(VM0_RAM_PA, VM0_RAM_SIZE, PLAT_XVM_SHM_PA, PLAT_XVM_SHM_SIZE) &&
               VM_RANGES_DISJOINT(VM1_RAM_PA, VM1_RAM_SIZE, PLAT_XVM_SHM_PA, PLAT_XVM_SHM_SIZE) &&
               VM_RANGES_DISJOINT(VM2_RAM_PA, VM2_RAM_SIZE, PLAT_XVM_SHM_PA, PLAT_XVM_SHM_SIZE),
               "Guest RAM and XVM physical windows must not overlap");

/* Guest MMIO IPA windows must be page-aligned, below RAM IPA, and disjoint. */
_Static_assert(VM_ALIGNED(PLAT_GUEST_UART_IPA, VM_PAGE_SIZE) &&
               VM_ALIGNED(VM_UART_SIZE, VM_PAGE_SIZE) &&
               VM_ALIGNED(PLAT_GUEST_GICD_IPA, VM_PAGE_SIZE) &&
               VM_ALIGNED(VM_GICD_SIZE, VM_PAGE_SIZE) &&
               VM_ALIGNED(PLAT_GUEST_GICR_IPA, VM_PAGE_SIZE) &&
               VM_ALIGNED(VM_GICR_SIZE(ESHINE_MAX_VCPUS), VM_PAGE_SIZE) &&
               VM_ALIGNED(PLAT_GUEST_VIRTIO_BLK_IPA, VM_PAGE_SIZE) &&
               VM_ALIGNED(PLAT_GUEST_VIRTIO_NET_IPA, VM_PAGE_SIZE) &&
               VM_ALIGNED(VIRTIO_EXT_BASE, VM_PAGE_SIZE) &&
               VM_ALIGNED(PLAT_GUEST_VIRTIO_RNG_IPA, VM_PAGE_SIZE) &&
               VM_ALIGNED(PLAT_GUEST_VIRTIO_CON_IPA, VM_PAGE_SIZE) &&
               VM_ALIGNED(PLAT_GUEST_VIRTIO_VSOCK_IPA, VM_PAGE_SIZE) &&
               VM_ALIGNED(VM_VIRTIO_SIZE, VM_PAGE_SIZE),
               "Guest MMIO IPA ranges must be 4KB page-aligned");
_Static_assert(VM_IN_WINDOW(PLAT_GUEST_UART_IPA, VM_UART_SIZE, 0UL, PLAT_GUEST_RAM_IPA) &&
               VM_IN_WINDOW(PLAT_GUEST_GICD_IPA, VM_GICD_SIZE, 0UL, PLAT_GUEST_RAM_IPA) &&
               VM_IN_WINDOW(PLAT_GUEST_GICR_IPA, VM_GICR_SIZE(ESHINE_MAX_VCPUS),
                            0UL, PLAT_GUEST_RAM_IPA) &&
               VM_IN_WINDOW(PLAT_GUEST_VIRTIO_BLK_IPA, VM_VIRTIO_SIZE,
                            0UL, PLAT_GUEST_RAM_IPA) &&
               VM_IN_WINDOW(PLAT_GUEST_VIRTIO_NET_IPA, VM_VIRTIO_SIZE,
                            0UL, PLAT_GUEST_RAM_IPA) &&
               VM_IN_WINDOW(VIRTIO_EXT_BASE, VM_VIRTIO_SIZE,
                            0UL, PLAT_GUEST_RAM_IPA) &&
               VM_IN_WINDOW(PLAT_GUEST_VIRTIO_RNG_IPA, VM_VIRTIO_SIZE,
                            0UL, PLAT_GUEST_RAM_IPA) &&
               VM_IN_WINDOW(PLAT_GUEST_VIRTIO_CON_IPA, VM_VIRTIO_SIZE,
                            0UL, PLAT_GUEST_RAM_IPA) &&
               VM_IN_WINDOW(PLAT_GUEST_VIRTIO_VSOCK_IPA, VM_VIRTIO_SIZE,
                            0UL, PLAT_GUEST_RAM_IPA),
               "Guest MMIO IPAs must reside below guest RAM IPA");
_Static_assert(VM_RANGES_DISJOINT(PLAT_GUEST_UART_IPA, VM_UART_SIZE,
                                  PLAT_GUEST_GICD_IPA, VM_GICD_SIZE) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_UART_IPA, VM_UART_SIZE,
                                  PLAT_GUEST_GICR_IPA, VM_GICR_SIZE(ESHINE_MAX_VCPUS)) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_UART_IPA, VM_UART_SIZE,
                                  PLAT_GUEST_VIRTIO_BLK_IPA, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_UART_IPA, VM_UART_SIZE,
                                  PLAT_GUEST_VIRTIO_NET_IPA, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_UART_IPA, VM_UART_SIZE,
                                  VIRTIO_EXT_BASE, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_UART_IPA, VM_UART_SIZE,
                                  PLAT_GUEST_VIRTIO_RNG_IPA, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_UART_IPA, VM_UART_SIZE,
                                  PLAT_GUEST_VIRTIO_CON_IPA, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_UART_IPA, VM_UART_SIZE,
                                  PLAT_GUEST_VIRTIO_VSOCK_IPA, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_GICD_IPA, VM_GICD_SIZE,
                                  VIRTIO_EXT_BASE, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_GICD_IPA, VM_GICD_SIZE,
                                  PLAT_GUEST_GICR_IPA, VM_GICR_SIZE(ESHINE_MAX_VCPUS)) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_GICD_IPA, VM_GICD_SIZE,
                                  PLAT_GUEST_VIRTIO_BLK_IPA, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_GICD_IPA, VM_GICD_SIZE,
                                  PLAT_GUEST_VIRTIO_NET_IPA, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_GICD_IPA, VM_GICD_SIZE,
                                  PLAT_GUEST_VIRTIO_RNG_IPA, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_GICD_IPA, VM_GICD_SIZE,
                                  PLAT_GUEST_VIRTIO_CON_IPA, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_GICD_IPA, VM_GICD_SIZE,
                                  PLAT_GUEST_VIRTIO_VSOCK_IPA, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_GICR_IPA, VM_GICR_SIZE(ESHINE_MAX_VCPUS),
                                  VIRTIO_EXT_BASE, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_GICR_IPA, VM_GICR_SIZE(ESHINE_MAX_VCPUS),
                                  PLAT_GUEST_VIRTIO_BLK_IPA, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_GICR_IPA, VM_GICR_SIZE(ESHINE_MAX_VCPUS),
                                  PLAT_GUEST_VIRTIO_NET_IPA, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_GICR_IPA, VM_GICR_SIZE(ESHINE_MAX_VCPUS),
                                  PLAT_GUEST_VIRTIO_RNG_IPA, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_GICR_IPA, VM_GICR_SIZE(ESHINE_MAX_VCPUS),
                                  PLAT_GUEST_VIRTIO_CON_IPA, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_GICR_IPA, VM_GICR_SIZE(ESHINE_MAX_VCPUS),
                                  PLAT_GUEST_VIRTIO_VSOCK_IPA, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_VIRTIO_BLK_IPA, VM_VIRTIO_SIZE,
                                  PLAT_GUEST_VIRTIO_NET_IPA, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_VIRTIO_BLK_IPA, VM_VIRTIO_SIZE,
                                  VIRTIO_EXT_BASE, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_VIRTIO_BLK_IPA, VM_VIRTIO_SIZE,
                                  PLAT_GUEST_VIRTIO_RNG_IPA, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_VIRTIO_BLK_IPA, VM_VIRTIO_SIZE,
                                  PLAT_GUEST_VIRTIO_CON_IPA, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_VIRTIO_BLK_IPA, VM_VIRTIO_SIZE,
                                  PLAT_GUEST_VIRTIO_VSOCK_IPA, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_VIRTIO_NET_IPA, VM_VIRTIO_SIZE,
                                  VIRTIO_EXT_BASE, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_VIRTIO_NET_IPA, VM_VIRTIO_SIZE,
                                  PLAT_GUEST_VIRTIO_RNG_IPA, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_VIRTIO_NET_IPA, VM_VIRTIO_SIZE,
                                  PLAT_GUEST_VIRTIO_CON_IPA, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_VIRTIO_NET_IPA, VM_VIRTIO_SIZE,
                                  PLAT_GUEST_VIRTIO_VSOCK_IPA, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(VIRTIO_EXT_BASE, VM_VIRTIO_SIZE,
                                  PLAT_GUEST_VIRTIO_RNG_IPA, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(VIRTIO_EXT_BASE, VM_VIRTIO_SIZE,
                                  PLAT_GUEST_VIRTIO_CON_IPA, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(VIRTIO_EXT_BASE, VM_VIRTIO_SIZE,
                                  PLAT_GUEST_VIRTIO_VSOCK_IPA, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_VIRTIO_RNG_IPA, VM_VIRTIO_SIZE,
                                  PLAT_GUEST_VIRTIO_CON_IPA, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_VIRTIO_RNG_IPA, VM_VIRTIO_SIZE,
                                  PLAT_GUEST_VIRTIO_VSOCK_IPA, VM_VIRTIO_SIZE) &&
               VM_RANGES_DISJOINT(PLAT_GUEST_VIRTIO_CON_IPA, VM_VIRTIO_SIZE,
                                  PLAT_GUEST_VIRTIO_VSOCK_IPA, VM_VIRTIO_SIZE),
               "Guest MMIO IPA ranges must be pairwise non-overlapping");

/*
 * Apply ACL changes to inactive slots when rebuilding their stage-2 tables.
 */
u8 vm_xvm_acl_flags[ESHINE_MAX_VMS] = {
    VM0_XVM_DEFAULT_ALLOW,
    VM1_XVM_DEFAULT_ALLOW,
    VM2_XVM_DEFAULT_ALLOW,
};
const struct mem_region vm_xvm_window = {
    .ipa = PLAT_XVM_SHM_IPA,
    .pa = PLAT_XVM_SHM_PA,
    .size = PLAT_XVM_SHM_SIZE,
    .attr = S2_ATTR_NORMAL,
};

_Static_assert(PLAT_XVM_SHM_SIZE == VM_BLOCK_SIZE &&
               VM_ALIGNED(PLAT_XVM_SHM_PA | PLAT_XVM_SHM_IPA, VM_BLOCK_SIZE),
               "XVM requires one aligned stage-2 block");
_Static_assert(VM_IN_WINDOW(PLAT_XVM_SHM_IPA, PLAT_XVM_SHM_SIZE,
                            PLAT_GUEST_RAM_IPA, PLAT_GUEST_RAM_IPA_END) &&
               VM_IN_WINDOW(PLAT_XVM_SHM_PA, PLAT_XVM_SHM_SIZE,
                            PLAT_RAM_BASE, PLAT_RAM_BASE + PLAT_RAM_SIZE),
               "XVM window must fit inside host RAM and guest RAM IPA bounds");

#define EMULATED(base, len, kind) \
    { .ipa = (base), .size = (len), .attr = S2_ATTR_EMULATED, .dev = (kind) }

const struct vm_desc vm_descs[ESHINE_MAX_VMS] = {
    [0] = {
        .id = 0U,
        .name = "vm0-rtos",
        .ram_ipa = VM0_RAM_IPA,
        .ram_pa = VM0_RAM_PA,
        .ram_size = VM0_RAM_SIZE,
        .entry = VM0_ENTRY,
        .n_vcpu = VM0_NVCPU,
        .cpu_mask = VM0_CPU_MASK,
        .cpu_map = { VM0_CPU0, VM0_CPU1 },
        .dtb_off = VM0_DTB_OFF,
        .dtb = eshine_dtb,
        .dtb_end = eshine_dtb_end,
        .xvm_eligible = VM0_XVM_ELIGIBLE,
        .xvm_default_allow = VM0_XVM_DEFAULT_ALLOW,
        .has_vnet = VM0_HAS_VNET,
        .n_mmio = 8U,
        .mmio = {
            EMULATED(PLAT_GUEST_UART_IPA, VM_UART_SIZE, VM_DEV_VUART),
            EMULATED(PLAT_GUEST_VIRTIO_BLK_IPA, VM_VIRTIO_SIZE, VM_DEV_VIRTIO),
            EMULATED(PLAT_GUEST_GICD_IPA, VM_GICD_SIZE, VM_DEV_VGICD),
            EMULATED(PLAT_GUEST_GICR_IPA, VM_GICR_SIZE(VM0_NVCPU), VM_DEV_VGICR),
            EMULATED(PLAT_GUEST_VIRTIO_NET_IPA, VM_VIRTIO_SIZE, VM_DEV_VIRTIO_NET),
            EMULATED(PLAT_GUEST_VIRTIO_RNG_IPA, VM_VIRTIO_SIZE, VM_DEV_VIRTIO_RNG),
            EMULATED(PLAT_GUEST_VIRTIO_CON_IPA, VM_VIRTIO_SIZE, VM_DEV_VIRTIO_CON),
            EMULATED(PLAT_GUEST_VIRTIO_VSOCK_IPA, VM_VIRTIO_SIZE, VM_DEV_VIRTIO_VSOCK),
        },
    },
    [1] = {
        .id = 1U,
        .name = "vm1-guest",
        .ram_ipa = VM1_RAM_IPA,
        .ram_pa = VM1_RAM_PA,
        .ram_size = VM1_RAM_SIZE,
        .entry = VM1_ENTRY,
        .n_vcpu = VM1_NVCPU,
        .cpu_mask = VM1_CPU_MASK,
        .cpu_map = { VM1_CPU0, VM1_CPU1 },
        .dtb_off = VM1_DTB_OFF,
        .dtb = eshine_dtb,
        .dtb_end = eshine_dtb_end,
        .xvm_eligible = VM1_XVM_ELIGIBLE,
        .xvm_default_allow = VM1_XVM_DEFAULT_ALLOW,
        .has_vnet = VM1_HAS_VNET,
        .n_mmio = 7U,
        .mmio = {
            EMULATED(PLAT_GUEST_UART_IPA, VM_UART_SIZE, VM_DEV_VUART),
            EMULATED(PLAT_GUEST_VIRTIO_BLK_IPA, VM_VIRTIO_SIZE, VM_DEV_VIRTIO),
            EMULATED(PLAT_GUEST_GICD_IPA, VM_GICD_SIZE, VM_DEV_VGICD),
            EMULATED(PLAT_GUEST_GICR_IPA, VM_GICR_SIZE(VM1_NVCPU), VM_DEV_VGICR),
            EMULATED(PLAT_GUEST_VIRTIO_RNG_IPA, VM_VIRTIO_SIZE, VM_DEV_VIRTIO_RNG),
            EMULATED(PLAT_GUEST_VIRTIO_CON_IPA, VM_VIRTIO_SIZE, VM_DEV_VIRTIO_CON),
            EMULATED(PLAT_GUEST_VIRTIO_VSOCK_IPA, VM_VIRTIO_SIZE, VM_DEV_VIRTIO_VSOCK),
        },
    },
    [2] = {
        .id = 2U,
        .name = "vm2-linux",
        .ram_ipa = VM2_RAM_IPA,
        .ram_pa = VM2_RAM_PA,
        .ram_size = VM2_RAM_SIZE,
        .entry = VM2_ENTRY,
        .n_vcpu = VM2_NVCPU,
        .cpu_mask = VM2_CPU_MASK,
        .cpu_map = { VM2_CPU0, VM2_CPU1 },
        .dtb_off = VM2_DTB_OFF,
        .dtb = eshine_linux_dtb,
        .dtb_end = eshine_linux_dtb_end,
        .xvm_eligible = VM2_XVM_ELIGIBLE,
        .xvm_default_allow = VM2_XVM_DEFAULT_ALLOW,
        .has_vnet = VM2_HAS_VNET,
        .n_mmio = 9U,
        .mmio = {
            EMULATED(PLAT_GUEST_UART_IPA, VM_UART_SIZE, VM_DEV_VUART),
            EMULATED(PLAT_GUEST_VIRTIO_BLK_IPA, VM_VIRTIO_SIZE, VM_DEV_VIRTIO),
            EMULATED(PLAT_GUEST_GICD_IPA, VM_GICD_SIZE, VM_DEV_VGICD),
            EMULATED(PLAT_GUEST_GICR_IPA, VM_GICR_SIZE(VM2_NVCPU), VM_DEV_VGICR),
            EMULATED(PLAT_GUEST_VIRTIO_NET_IPA, VM_VIRTIO_SIZE, VM_DEV_VIRTIO_NET),
            EMULATED(PLAT_GUEST_VIRTIO_RNG_IPA, VM_VIRTIO_SIZE, VM_DEV_VIRTIO_RNG),
            EMULATED(PLAT_GUEST_VIRTIO_CON_IPA, VM_VIRTIO_SIZE, VM_DEV_VIRTIO_CON),
            EMULATED(PLAT_GUEST_VIRTIO_VSOCK_IPA, VM_VIRTIO_SIZE, VM_DEV_VIRTIO_VSOCK),
            EMULATED(VIRTIO_EXT_BASE, VM_VIRTIO_SIZE, VM_DEV_EXT),
        },
    },
};

#undef EMULATED

const struct vm_desc *vm_desc_get(u32 id)
{
    return (id < ESHINE_MAX_VMS) ? &vm_descs[id] : NULL;
}

bool vm_guest_ram_contains(u64 pa, u64 len)
{
    for (u32 id = 0; id < ESHINE_MAX_VMS; id++) {
        const struct vm_desc *desc = &vm_descs[id];
        u64 offset = pa - desc->ram_pa;
        if (pa >= desc->ram_pa && offset < desc->ram_size && len <= desc->ram_size - offset)
            return true;
    }
    return false;
}

u32 vm_cpu_map[ESHINE_MAX_VMS][ESHINE_MAX_VCPUS] = {
    { VM0_CPU0, VM0_CPU1 },
    { VM1_CPU0, VM1_CPU1 },
    { VM2_CPU0, VM2_CPU1 },
};

u32 vm_vcpu_count(u32 id)
{
    return (id < ESHINE_MAX_VMS) ? vm_descs[id].n_vcpu : 0U;
}

/*
 * Device DMA is confined to private RAM. The CPU-only XVM mapping may be
 * revoked while a device request is in flight.
 */
static enum vm_dma_result dma_private_range(const struct mem_region *ram,
                                            u64 ipa, u64 size)
{
    if (ipa < ram->ipa)
        return VM_DMA_BELOW_BASE;
    if (size > ram->size)
        return VM_DMA_TOO_LONG;
    /* Empty ranges may start at the exclusive end of RAM. */
    if (ipa - ram->ipa > ram->size - size)
        return VM_DMA_PAST_END;
    return VM_DMA_OK;
}

/* Static policy only. No stream is attached or programmed here. */
#define DMA_STREAM_LIMIT 8U
#define DMA_READ  1U
#define DMA_WRITE 2U

struct dma_range {
    u64 ipa, size;
    u32 access;
};

struct dma_stream {
    bool assigned;
    u32 sid, owner;
    struct dma_range grant;
    struct dma_range leaf;
    u64 leaf_pa;
};

static const struct dma_stream dma_streams[DMA_STREAM_LIMIT];

struct dma_domain {
    struct mem_region ram;
    u32 access;
};

static bool dma_domain_build(const struct eshine_vm *vm,
                             const struct dma_range *grant,
                             struct dma_domain *domain)
{
    const struct mem_region *ram = &vm->mem[0];
    const struct vm_desc *desc = &vm_descs[vm->vmid];

    if (!vm->n_mem || ram->attr != S2_ATTR_NORMAL ||
        ram->ipa != desc->ram_ipa || ram->pa != desc->ram_pa ||
        ram->size != desc->ram_size || !grant->size || !grant->access ||
        (grant->access & ~(DMA_READ | DMA_WRITE)) ||
        !VM_ALIGNED(grant->ipa | grant->size, VM_PAGE_SIZE) ||
        dma_private_range(ram, grant->ipa, grant->size) != VM_DMA_OK)
        return false;
    domain->access = grant->access;
    domain->ram = (struct mem_region) {
        .ipa = grant->ipa,
        .pa = ram->pa + (grant->ipa - ram->ipa),
        .size = grant->size,
        .attr = S2_ATTR_NORMAL,
    };
    return true;
}

/* One proposed mapping per stream. Check backing and permissions separately
 * from the approved window before accepting the static configuration. */
static bool dma_leaf_valid(const struct dma_domain *domain,
                           const struct dma_range *leaf, u64 pa)
{
    const struct mem_region *ram = &domain->ram;

    return leaf->size && leaf->access && !(leaf->access & ~domain->access) &&
           VM_ALIGNED(leaf->ipa | pa | leaf->size, VM_PAGE_SIZE) &&
           dma_private_range(ram, leaf->ipa, leaf->size) == VM_DMA_OK &&
           pa == ram->pa + (leaf->ipa - ram->ipa);
}

bool vm_dma_plan_valid(const struct eshine_vm *vm)
{
    if (vm->vmid >= ESHINE_MAX_VMS || vm != &vm_table[vm->vmid])
        return false;
    for (u32 i = 0; i < DMA_STREAM_LIMIT; i++) {
        const struct dma_stream *s = &dma_streams[i];
        struct dma_domain domain;

        if (!s->assigned)
            continue;
        if (s->owner >= ESHINE_MAX_VMS || s->sid >= 0x10000U)
            return false;
        if (s->owner == vm->vmid &&
            (!dma_domain_build(vm, &s->grant, &domain) ||
             !dma_leaf_valid(&domain, &s->leaf, s->leaf_pa)))
            return false;
        for (u32 j = 0; j < i; j++)
            if (dma_streams[j].assigned && dma_streams[j].sid == s->sid)
                return false;
    }
    return true;
}

/*
 * A peer or the host may map a queue while holding a device lock. Never
 * nest the slot lock here. Each physical CPU owns one row per real VM.
 */
static void dma_count_reject(const struct eshine_vm *vm, enum vm_dma_result why)
{
    u64 id = vm->vmid;
    u32 cpu = cpu_id();
    u64 flags, value, *count;

    if (id >= ESHINE_MAX_VMS || vm != &vm_table[id] ||
        cpu >= VM_HOST_CPUS || (u32)why >= VM_DMA_REJECT_COUNT)
        return;
    count = &vm_life[id].dma_rejects[cpu][why];
    __asm__ volatile("mrs %0, daif\n\tmsr daifset, #2" : "=r"(flags) :: "memory");
    value = __atomic_load_n(count, __ATOMIC_RELAXED);
    __atomic_store_n(count, value + 1, __ATOMIC_RELAXED);
    __asm__ volatile("msr daif, %0" :: "r"(flags) : "memory");
}

u64 vm_ipa_to_pa(const struct eshine_vm *vm, u64 ipa, u64 size)
{
    const struct mem_region *ram = &vm->mem[0];
    enum vm_dma_result result = dma_private_range(ram, ipa, size);

    if (result != VM_DMA_OK) {
        dma_count_reject(vm, result);
        return 0;
    }
    return ram->pa + (ipa - ram->ipa);
}

int vm_net_configure(bool enabled)
{
    enum vm_state rt_state, linux_state;
    int ret = -1;
    u64 f0 = vm_slot_lock(0);
    u64 f2 = vm_slot_lock(2);

    rt_state = vm_table[0].state;
    linux_state = vm_table[2].state;
    if (!vm_life[0].reserved && !vm_life[2].reserved &&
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

    if (id >= ESHINE_MAX_VMS || !vm_descs[id].xvm_eligible)
        return -1;
    vm = &vm_table[id];
    flags = vm_slot_lock(id);
    if (vm_life[id].reserved) {
        vm_slot_unlock(id, flags);
        return -1;
    }
    had = vm_xvm_acl_flags[id];
    now = on ? 1 : 0;
    if (had != now && vm->state != VM_INIT && vm->state != VM_DEAD) {
        if (stage2_window_toggle(&vm->space, &vm->mem[1], now) < 0) {
            vm_slot_unlock(id, flags);
            return -1;
        }
        vm->n_mem = now ? 2 : 1;
    }
    vm_xvm_acl_flags[id] = (u8)now;
    vm_slot_unlock(id, flags);
    return 0;
}
