/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_VM_INTERNAL_H
#define ESHINE_VM_INTERNAL_H

/*
 * Private contract of the VM modules (vm_life.c, vm_cfg.c, vm_sched.c)
 * and the public entries kept in vm.c. Not a public API.
 */
#include "kernel/include/vm.h"

#define VM_HOST_CPUS  PLAT_HOST_CPUS
#define VM_RAM_IPA    PLAT_GUEST_RAM_IPA
#define VM_UART_IPA   PLAT_GUEST_UART_IPA
#define VM_UART_SIZE  0x1000UL
#define VM_DTB_BUDGET 0x10000UL

/* Host-only drain reasons, distinct from vCPU return values. */
#define HOST_KILL  6UL
#define HOST_PAUSE 7UL
#define HOST_RESET 8UL

enum vm_dma_result {
    VM_DMA_BELOW_BASE,
    VM_DMA_TOO_LONG,
    VM_DMA_PAST_END,
    VM_DMA_REJECT_COUNT,
    VM_DMA_OK = VM_DMA_REJECT_COUNT
};

enum vm_event {
    VM_TRAP_HVC,
    VM_TRAP_MMIO,
    VM_TRAP_IRQ,
    VM_EXIT_PREEMPT,
    VM_EXIT_YIELD,
    VM_EXIT_RESET,
    VM_EXIT_FAULT,
    VM_EXIT_WAIT,
    VM_EXIT_NORMAL,
    VM_EVENT_COUNT
};

/* One VM-local software event. No hardware interrupt identifier. */
#define VCON_QUEUE_EVENT 0U /* interrupt status bit 0 */
struct vm_event_route {
    u64 generation;
    u32 owner;
    u32 device;
    u32 event;
    u32 target;
    bool bound;
};

/*
 * Admission and retirement use the same per-slot lock. No guest, device
 * cleanup or console output runs inside the critical section.
 */
struct vm_lifetime {
    unsigned long lock;
    u32 active;
    bool reserved;
    u64 reason;
    u64 generation;
    struct vm_event_route con_route;
    u64 events[ESHINE_MAX_VCPUS][VM_EVENT_COUNT];
    u64 dma_rejects[VM_HOST_CPUS][VM_DMA_REJECT_COUNT];
};

struct vm_ipa_range {
    u64 ipa;
    u64 size;
};

struct vm_desc {
    u32 id;
    const char *name;
    u64 ram_ipa;
    u64 ram_pa;
    u64 ram_size;
    u64 entry;
    u32 n_vcpu;
    u32 cpu_mask;
    u32 cpu_map[ESHINE_MAX_VCPUS];
    u64 dtb_off;                   /* Offset into this VM's private RAM. */
    const unsigned char *dtb;
    const unsigned char *dtb_end;
    u8  xvm_eligible;              /* Default-deny: 0 rejects XVM ACL grant. */
    u8  xvm_default_allow;
    u8  has_vnet;
    u32 n_mmio;
    struct vm_ipa_range mmio[ESHINE_MAX_DEV];
};

struct vm_geometry {
    u64 ram_pa;
    u64 ram_size;
    u64 entry;
    u32 n_vcpu;
    u64 dtb_off;                   /* Offset into this VM's private RAM. */
    const unsigned char *dtb;
    const unsigned char *dtb_end;
};

extern struct eshine_vm vm_table[ESHINE_MAX_VMS];
extern struct vm_lifetime vm_life[ESHINE_MAX_VMS];

/* Fixed configuration and memory windows (vm_cfg.c). */
extern const struct vm_desc vm_descs[ESHINE_MAX_VMS];
extern const struct vm_geometry vm_geo[ESHINE_MAX_VMS];
extern const struct mem_region vm_xvm_window;
extern u8 vm_xvm_acl_flags[ESHINE_MAX_VMS];

bool vm_dma_plan_valid(const struct eshine_vm *vm);
const struct vm_desc *vm_desc_get(u32 id);

/* Bound repeated wakes when a guest fails to rearm its timer (vm_sched.c). */
extern u16 vm_wake_retries[ESHINE_MAX_VMS * ESHINE_MAX_VCPUS];
extern u64 vm_wake_retries_cval[ESHINE_MAX_VMS * ESHINE_MAX_VCPUS];

void vm_count_event(const struct vcpu *v, enum vm_event event);
void vm_id_label(u32 id);
void vm_finish_drain(u32 id, u64 reason);

#endif /* ESHINE_VM_INTERNAL_H */
