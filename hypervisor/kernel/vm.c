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

struct vcpu *vm_vcpu_idx(u32 id, u32 vidx)
{
    if (id >= ESHINE_MAX_VMS || vidx >= ESHINE_MAX_VCPUS)
        return &vm_table[0].vcpus[0];
    return &vm_table[id].vcpus[vidx];
}

struct vcpu *vm_vcpu(u32 id)
{
    return &vm_table[id].vcpus[0];
}

struct eshine_vm *vm_of_vcpu(struct vcpu *v)
{
    u32 id;

    for (id = 0; id < ESHINE_MAX_VMS; id++) {
        u32 vi;

        for (vi = 0; vi < ESHINE_MAX_VCPUS; vi++)
            if (&vm_table[id].vcpus[vi] == v)
                return &vm_table[id];
    }
    panic("vm_of_vcpu: vcpu not in vm_table");
}

void vm_s2_ram_dump(u32 id)
{
    const struct eshine_vm *vm = &vm_table[id];

    console_lock();
    vm_id_label(id);
    if (vm->state == VM_INIT || vm->state == VM_DEAD) {
        console_puts("no live stage-2 table\n");
    } else {
        console_puts("s2 ram l2=0x");
        console_puthex(vm->space.l2_ram[0]);
        console_puts("\n");
    }
    console_unlock();
}

void vm_dbg_dump(void)
{
    u32 id, vi;

    for (id = 0; id < ESHINE_MAX_VMS; id++) {
        struct eshine_vm *vm = &vm_table[id];

        for (vi = 0; vi < ESHINE_MAX_VCPUS; vi++) {
            char c[3];

            c[0] = (char)('0' + id);
            c[1] = (char)('0' + vi);
            c[2] = '\0';
            console_puts("vm");
            console_putc(c[0]);
            console_puts(".v");
            console_putc(c[1]);
            console_puts(": mdscr=0x");
            console_puthex(vm->vcpus[vi].mdscr);
            console_puts("\n");
        }
    }
}

void vm_list(void)
{
    u32 i;

    console_puts("VM table:\n");
    for (i = 0; i < ESHINE_MAX_VMS; i++) {
        struct eshine_vm *vm = &vm_table[i];

        console_puts("  [");
        util_putdec(i);
        console_puts("] ");
        console_puts(vm_state_name(vm->state));
        if (vm->state != VM_INIT) {
            console_puts("  ram ");
            console_puthex(vm->mem[0].pa);
            console_puts("  entry ");
            console_puthex(vm->vcpus[0].pc);
        }
        console_putc('\n');
    }
}

void vm_rx_dump(void)
{
    static const char hex[] = "0123456789abcdef";
    u32 i;
    u64 lr0, lr1, lr2, lr3;

    __asm__ volatile("mrs %0, ich_lr0_el2" : "=r"(lr0));
    __asm__ volatile("mrs %0, ich_lr1_el2" : "=r"(lr1));
    __asm__ volatile("mrs %0, ich_lr2_el2" : "=r"(lr2));
    __asm__ volatile("mrs %0, ich_lr3_el2" : "=r"(lr3));
    console_puts("vmrx: owner=");
    if (sched_console_owner)
        console_puthex((u64)sched_console_owner);
    else
        console_puts("host");
    console_puts(" lr0=");
    console_puthex(lr0);
    console_puts(" lr1=");
    console_puthex(lr1);
    console_puts(" lr2=");
    console_puthex(lr2);
    console_puts(" lr3=");
    console_puthex(lr3);
    console_puts("\n");
    for (i = 0; i < ESHINE_MAX_VMS; i++) {
        struct eshine_vm *vm = &vm_table[i];
        u32 k = vm->vu.rx_t;

        if (vm->state == VM_INIT)
            continue;
        console_puts("  [");
        util_putdec(i);
        console_puts("] h=");
        util_putdec(vm->vu.rx_h);
        console_puts(" t=");
        util_putdec(vm->vu.rx_t);
        console_puts(" ris=");
        console_puthex(vm->vu.ris);
        console_puts(" imsc=");
        console_puthex(vm->vu.imsc);
        console_puts(" cr=");
        console_puthex(vm->vu.cr);
        console_puts(" rx:");
        while (k != vm->vu.rx_h) {
            u8 b = (u8)vm->vu.rx[k];

            console_putc(hex[(b >> 4) & 0xFu]);
            console_putc(hex[b & 0xFu]);
            console_putc(' ');
            k = (k + 1u) % VUART_RX_SIZE;
        }
        console_puts("\n");
    }
    {
        u64 sgi = gicr_for_cpu(0) + GICR_SGI_OFFSET;
#define RD32(a) (*(volatile u32 *)(a))

        {
            u64 vc, vv, vs;

            __asm__ volatile("mrs %0, cntv_ctl_el0" : "=r"(vc));
            __asm__ volatile("mrs %0, cntv_cval_el0" : "=r"(vv));
            __asm__ volatile("mrs %0, cntvct_el0" : "=r"(vs));
            console_puts("  cntv: ctl=");
            console_puthex(vc);
            console_puts(" cval=");
            console_puthex(vv);
            console_puts(" now=");
            console_puthex(vs);
            console_puts(" hpctl=");
            __asm__ volatile("mrs %0, cnthp_ctl_el2" : "=r"(vc));
            console_puthex(vc);
            console_puts(" hpcval=");
            __asm__ volatile("mrs %0, cnthp_cval_el2" : "=r"(vv));
            console_puthex(vv);
            console_puts(" hcr=");
            __asm__ volatile("mrs %0, ich_hcr_el2" : "=r"(vv));
            console_puthex(vv);
            console_puts(" vmcr=");
            __asm__ volatile("mrs %0, ich_vmcr_el2" : "=r"(vv));
            console_puthex(vv);
            console_puts("\n");
        }
        console_puts("  gicr0: pend=");
        console_puthex(RD32(sgi + 0x200));
        console_puts(" act=");
        console_puthex(RD32(sgi + 0x300));
        console_puts(" en=");
        console_puthex(RD32(sgi + 0x100));
        console_puts(" p26=");
        console_puthex(RD32(sgi + 0x418));
        console_puts(" p27=");
        console_puthex(RD32(sgi + 0x41c));
        console_puts("\n");
    }
}

void vm_state_demo(void)
{
    static struct eshine_vm demo;
    static const enum vm_state path[] = {
        VM_CREATED, VM_RUNNING, VM_PAUSED, VM_RUNNING, VM_TEARDOWN, VM_DEAD,
    };
    u32 i;

    demo.state = VM_INIT;
    console_puts("VM state machine (lifecycle first):\n");
    console_puts("  VM_INIT -> VM_CREATED -> VM_RUNNING <-> VM_PAUSED\n");
    console_puts("  VM_RUNNING/VM_PAUSED -> VM_TEARDOWN -> VM_DEAD\n");
    console_puts("  any other transition: panic (default-deny)\n");

    console_puts("demo walk:");
    for (i = 0; i < sizeof(path) / sizeof(path[0]); i++) {
        vm_transition(&demo, path[i]);
        console_puts(" ");
        console_puts(vm_state_name(demo.state));
    }
    console_puts("\n");
}
