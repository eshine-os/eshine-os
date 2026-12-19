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
 * Apply ACL changes to inactive slots when rebuilding their stage-2 tables.
 */
u8 vm_xvm_acl_flags[ESHINE_MAX_VMS] = { 1, 1, 0 };
const struct mem_region vm_xvm_window = {
    .ipa = PLAT_XVM_SHM_IPA,
    .pa = PLAT_XVM_SHM_PA,
    .size = PLAT_XVM_SHM_SIZE,
    .attr = S2_ATTR_NORMAL,
};

_Static_assert(PLAT_XVM_SHM_SIZE == 0x200000UL &&
               ((PLAT_XVM_SHM_PA | PLAT_XVM_SHM_IPA) & 0x1fffffUL) == 0,
               "XVM requires one aligned stage-2 block");
_Static_assert(PLAT_XVM_SHM_IPA >= PLAT_GUEST_RAM_IPA + PLAT_VM0_RAM_SIZE &&
               PLAT_XVM_SHM_IPA >= PLAT_GUEST_RAM_IPA + PLAT_VM1_RAM_SIZE &&
               PLAT_XVM_SHM_IPA <= PLAT_GUEST_RAM_IPA_END - PLAT_XVM_SHM_SIZE,
               "XVM must fit above both guests' private RAM");
_Static_assert(PLAT_XVM_SHM_PA >= PLAT_VM0_RAM_PA + PLAT_VM0_RAM_SIZE &&
               PLAT_XVM_SHM_PA >= PLAT_VM1_RAM_PA + PLAT_VM1_RAM_SIZE &&
               PLAT_XVM_SHM_PA <= PLAT_VM2_RAM_PA - PLAT_XVM_SHM_SIZE,
               "XVM must fit between private RAM slots");

const struct vm_geometry vm_geo[ESHINE_MAX_VMS] = {
    [0] = { PLAT_VM0_RAM_PA, PLAT_VM0_RAM_SIZE, PLAT_GUEST_RAM_IPA, 2, 0xF00000UL,
            eshine_dtb, eshine_dtb_end },
    [1] = { PLAT_VM1_RAM_PA, PLAT_VM1_RAM_SIZE, PLAT_GUEST_RAM_IPA, 1, 0xF00000UL,
            eshine_dtb, eshine_dtb_end },
    [2] = { PLAT_VM2_RAM_PA, PLAT_VM2_RAM_SIZE, PLAT_GUEST_RAM_IPA + 0x80000UL, 2, 0x7F00000UL,
            eshine_linux_dtb, eshine_linux_dtb_end },
};

bool vm_guest_ram_contains(u64 pa, u64 len)
{
    for (u32 id = 0; id < ESHINE_MAX_VMS; id++) {
        const struct vm_geometry *geo = &vm_geo[id];
        u64 offset = pa - geo->ram_pa;
        if (pa >= geo->ram_pa && offset < geo->ram_size && len <= geo->ram_size - offset)
            return true;
    }
    return false;
}

u32 vm_cpu_map[ESHINE_MAX_VMS][ESHINE_MAX_VCPUS] = {
    {0, 3}, {0, 0}, {1, 2},
};

u32 vm_vcpu_count(u32 id)
{
    return vm_geo[id].n_vcpu;
}

/*
 * Device DMA is confined to private RAM. The CPU-only XVM mapping may be
 * revoked while a device request is in flight.
 */
u64 vm_ipa_to_pa(const struct eshine_vm *vm, u64 ipa, u64 size)
{
    const struct mem_region *ram = &vm->mem[0];

    if (ipa < ram->ipa || size > ram->size || ipa - ram->ipa > ram->size - size)
        return 0;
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

    if (id >= ESHINE_MAX_VMS || (id != 0 && id != 1))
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
