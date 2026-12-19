/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_VM_INTERNAL_H
#define ESHINE_VM_INTERNAL_H

/*
 * Private contract of the VM modules (vm_life.c, vm_cfg.c, vm_sched.c)
 * and the public entries kept in vm.c. Not a public API.
 */
#include "kernel/include/vm.h"

#define VM_RAM_IPA    PLAT_GUEST_RAM_IPA
#define VM_UART_IPA   PLAT_GUEST_UART_IPA
#define VM_UART_SIZE  0x1000UL
#define VM_DTB_BUDGET 0x10000UL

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
extern const struct vm_geometry vm_geo[ESHINE_MAX_VMS];
extern const struct mem_region vm_xvm_window;
extern u8 vm_xvm_acl_flags[ESHINE_MAX_VMS];

/* Bound repeated wakes when a guest fails to rearm its timer (vm_sched.c). */
extern u16 vm_wake_retries[ESHINE_MAX_VMS * ESHINE_MAX_VCPUS];
extern u64 vm_wake_retries_cval[ESHINE_MAX_VMS * ESHINE_MAX_VCPUS];

void vm_id_label(u32 id);
void vm_finish_drain(u32 id, u64 reason);

#endif /* ESHINE_VM_INTERNAL_H */