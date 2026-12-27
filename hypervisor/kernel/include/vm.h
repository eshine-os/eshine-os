/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_VM_H
#define ESHINE_VM_H

#include <stdbool.h>
#include "arch/arm64/include/mm.h"
#include "drivers/include/vuart.h"
#include "drivers/include/virtio.h"
#include "drivers/include/virtio_rng.h"
#include "drivers/include/virtio_con.h"
#include "drivers/include/virtio_vsock.h"
#include "drivers/include/vgic.h"
#include "kernel/include/types.h"
#include "kernel/include/vcpu.h"

#define ESHINE_MAX_VMS    3
#define ESHINE_MAX_VCPUS  2
u32 vm_host_cpu(u32 id, u32 vi);
/* Each vCPU stays on its assigned physical CPU. */
#define ESHINE_MAX_MEM    4
#define ESHINE_MAX_DEV    10
#define VM_DEV_EXT 6UL

#define VM_DEV_VUART  1UL
#define VM_DEV_VIRTIO 2UL
#define VM_DEV_VGICD  3UL
#define VM_DEV_VGICR  4UL
#define VM_DEV_VIRTIO_NET   5UL
#define VM_DEV_VIRTIO_RNG   7UL
#define VM_DEV_VIRTIO_CON   8UL
#define VM_DEV_VIRTIO_VSOCK 9UL

enum vm_state {
    VM_INIT,
    VM_CREATED,
    VM_RUNNING,
    VM_PAUSED,
    VM_TEARDOWN,
    VM_DEAD,
    VM_STATE_MAX,
};

struct eshine_vm {
    volatile enum vm_state state;
    u64 vmid;
    u32 n_mem, n_dev;
    struct vcpu       vcpus[ESHINE_MAX_VCPUS];
    struct mem_region mem[ESHINE_MAX_MEM];
    struct vm_device  devices[ESHINE_MAX_DEV];
    struct vuart        vu;
    struct virtio_mmio  virtio;
    struct virtio_net   vnet;
    struct virtio_rng   vrng;
    struct virtio_con   vcon;
    struct virtio_vsock vsock;
    struct vgic         vgic;
    struct vm_space   space;
};

const char *vm_state_name(enum vm_state s);
void vm_transition(struct eshine_vm *vm, enum vm_state next);

int  vm_create(u32 id);
int  vm_start(u32 id);
int  vm_pause(u32 id);
/* Synchronous reset: negative if denied, zero on success, positive on failure. */
int  vm_reset(u32 id);
struct vcpu *vm_vcpu(u32 id);
struct vcpu *vm_vcpu_idx(u32 id, u32 vidx);
struct eshine_vm *vm_of_vcpu(struct vcpu *v);
u64 vm_slot_lock(u32 id);
void vm_slot_unlock(u32 id, u64 flags);
struct vcpu *vm_vtimer_runnable_owner(u32 cpu);
u64 vm_psci_cpu_on(struct vcpu *caller, u64 mpidr, u64 entry, u64 ctx);
u64 vm_psci_affinity_info(struct vcpu *caller, u64 mpidr);
/* Caller owns an active vCPU or the reserved slot. Zero is unbound. */
u64 vm_device_generation(const struct eshine_vm *vm);
u64 vm_ipa_to_pa(const struct eshine_vm *vm, u64 ipa, u64 size);
/* Zero means accepted. Wait for VM_DEAD for completion. */
int  vm_kill(u32 id);
void vm_list(void);
bool vm_info_dump(u32 id);
bool vm_guest_ram_contains(u64 pa, u64 len);
void vm_dbg_dump(void);
void vm_s2_ram_dump(u32 id);
int vm_net_configure(bool enabled);
int vm_xvm_acl(u32 id, u32 on);
u64 vm_quanta_of(u32 id);
u64 vm_preempts_of(u32 id);
void vm_preempt_tick(u32 id);
void vm_trail_dump(u32 n, int cpu_f);
bool vm_is_linux(u32 id);
u32 vm_vcpu_count(u32 id);
void vm_rx_dump(void);
void vm_trail_dump(u32 n, int cpu_f);
void trail_add(u32 ev, u64 a, u64 b);

#endif /* ESHINE_VM_H */
