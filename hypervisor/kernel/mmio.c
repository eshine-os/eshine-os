/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "arch/arm64/include/mm.h"
#include "drivers/include/gicv3.h"
#include "drivers/include/virtio.h"
#include "drivers/include/virtio_rng.h"
#include "drivers/include/virtio_con.h"
#include "drivers/include/virtio_vsock.h"
#include "drivers/include/vuart.h"
#include "drivers/include/vgic.h"
#include "kernel/include/console.h"
#include "kernel/include/mmio.h"
#include "kernel/include/sched.h"
#include "kernel/include/vcpu.h"
#include "kernel/include/vm.h"

void mmio_dispatch(struct vcpu *v, u64 esr) __attribute__((noreturn));

void mmio_dispatch(struct vcpu *v, u64 esr)
{
    u64 iss = esr & 0x1FFFFFFUL;
    struct eshine_vm *vm = vm_of_vcpu(v);
    struct eshine_vm *own_vm = sched_console_owner ?
                               vm_of_vcpu(sched_console_owner) : NULL;
    u64 hpfar, far, ipa;
    u32 i;

    /* Without ISV the syndrome cannot identify the data register. */
    if (!((iss >> 24) & 1UL))
        guest_fault(v, esr);
    /* HPFAR_EL2 supplies the IPA page and FAR_EL2 supplies the offset. */
    __asm__ volatile("mrs %0, hpfar_el2" : "=r"(hpfar));
    __asm__ volatile("mrs %0, far_el2" : "=r"(far));
    ipa = (hpfar << 8) | (far & 0xFFFUL);

    for (i = 0; i < vm->n_dev; i++) {
        const struct vm_device *d = &vm->devices[i];

        if (d->attr != S2_ATTR_EMULATED)
            continue;
        if (ipa < d->ipa || ipa >= d->ipa + d->size)
            continue;
        {
            u32 srt = (u32)((iss >> 16) & 0x1FUL);
            u32 sas = (u32)((iss >> 22) & 0x3UL);
            u32 size = 1u << sas;
            bool wnr = ((iss >> 6) & 1UL) != 0;

            switch (d->dev) {
            case VM_DEV_VUART:
                if (wnr)
                    vuart_mmio_write(&vm->vu, (u32)vm->vmid, ipa - d->ipa,
                                     v->gprs[srt],
                                     own_vm == vm);
                else if (srt != 31)
                    v->gprs[srt] = vuart_mmio_read(&vm->vu, ipa - d->ipa);
                break;
            case VM_DEV_VIRTIO:
                if (wnr)
                    virtio_mmio_write(vm, (u32)vm->vmid, ipa - d->ipa,
                                      v->gprs[srt]);
                else if (srt != 31)
                    v->gprs[srt] = virtio_mmio_read(vm, (u32)vm->vmid,
                                                    ipa - d->ipa);
                break;
            case VM_DEV_EXT:
                if (wnr)
                    virtio_ext_mmio(vm, ipa - d->ipa, true, srt == 31 ? 0 : v->gprs[srt]);
                else if (srt != 31)
                    v->gprs[srt] = virtio_ext_mmio(vm, ipa - d->ipa, false, 0);
                break;
            case VM_DEV_VIRTIO_NET:
                if (wnr)
                    virtio_net_mmio_write(vm, (u32)vm->vmid, ipa - d->ipa,
                                          v->gprs[srt]);
                else if (srt != 31)
                    v->gprs[srt] = virtio_net_mmio_read(vm, (u32)vm->vmid,
                                                        ipa - d->ipa);
                break;
            case VM_DEV_VIRTIO_RNG:
                if (wnr)
                    virtio_rng_mmio_write(vm, (u32)vm->vmid, ipa - d->ipa,
                                          srt == 31 ? 0 : v->gprs[srt]);
                else if (srt != 31)
                    v->gprs[srt] = virtio_rng_mmio_read(vm, (u32)vm->vmid,
                                                        ipa - d->ipa);
                break;
            case VM_DEV_VIRTIO_CON:
                if (wnr)
                    virtio_con_mmio_write(vm, (u32)vm->vmid, ipa - d->ipa,
                                          srt == 31 ? 0 : v->gprs[srt]);
                else if (srt != 31)
                    v->gprs[srt] = virtio_con_mmio_read(vm, (u32)vm->vmid,
                                                        ipa - d->ipa);
                break;
            case VM_DEV_VIRTIO_VSOCK:
                if (wnr)
                    virtio_vsock_mmio_write(vm, (u32)vm->vmid, ipa - d->ipa,
                                            srt == 31 ? 0 : v->gprs[srt]);
                else if (srt != 31)
                    v->gprs[srt] = virtio_vsock_mmio_read(vm, (u32)vm->vmid,
                                                          ipa - d->ipa);
                break;
            case VM_DEV_VGICD:
                if (wnr) {
                    u32 spi_id, spi_target;
                    u8 spi_prio;

                    vgic_dist_mmio_write(&vm->vgic, (u32)(ipa - d->ipa),
                                         srt == 31 ? 0UL : v->gprs[srt], size);
                    while (vgic_spi_take_any(&vm->vgic, &spi_id, &spi_prio,
                                             &spi_target)) {
                        if (spi_target < vm_vcpu_count(vm->vmid)) {
                            struct vcpu *tv = &vm->vcpus[spi_target];

                            vgic_vcpu_inject_spi(tv, spi_id, spi_prio);
                            if (tv != v) {
                                if (tv->wait_state == 1UL) {
                                    tv->wait_state = 0UL;
                                    tv->wait_reason = 0UL;
                                }
                                sched_poke_cpu(vm_cpu_map[vm->vmid][spi_target]);
                            }
                        }
                    }
                } else if (srt != 31) {
                    v->gprs[srt] = vgic_dist_mmio_read(&vm->vgic,
                                                        (u32)(ipa - d->ipa),
                                                        size);
                }
                break;
            case VM_DEV_VGICR:
                {
                    u64 roff = ipa - d->ipa;
                    u32 frame = (u32)(roff >> 17);

                    if (wnr)
                        vgic_redist_mmio_write(&vm->vgic, frame,
                                               (u32)(roff & 0x1FFFFUL),
                                               srt == 31 ? 0UL : v->gprs[srt],
                                               size);
                    else if (srt != 31)
                        v->gprs[srt] = vgic_redist_mmio_read(&vm->vgic,
                                                             frame,
                                                             (u32)(roff & 0x1FFFFUL),
                                                             size);
                }
                break;
            default:
                guest_fault(v, esr);
            }
        }
        v->pc += 4UL;
        resume_or_preempt(v);
    }
    guest_fault(v, esr);
}
