/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_VM_H
#define ESHINE_VM_H

#include <stdbool.h>
#include "arch/arm64/include/mm.h"     /* mem_region/vm_device/vm_space */
#include "drivers/include/vuart.h"     /* per-VM 仿真串口(第六站) */
#include "drivers/include/virtio.h"    /* per-VM virtio-blk(第十站) */
#include "drivers/include/vgic.h"      /* per-VM vGIC(第十二站) */
#include "kernel/include/types.h"
#include "kernel/include/vcpu.h"

#define ESHINE_MAX_VMS    3           /* 槽 0/1 裸机双客;槽 2 Linux(第十四站) */
#define ESHINE_MAX_VCPUS  2           /* 站19D:vm2 双 vCPU;vm0/vm1 仍单 */
extern u32 vm_cpu_map[ESHINE_MAX_VMS][ESHINE_MAX_VCPUS];
/* 站19D 拓扑:vm_cpu_map[vm][vcpu] = 归属物理核。
 *   pcpu0:宿主 shell + 泵{vm0.v0, vm1.v0}(1s 量子,现状)
 *   pcpu1:专泵 vm2.vcpu0(跑到出)
 *   pcpu2:专泵 vm2.vcpu1(guest 的 PSCI CPU_ON 后才有帧,跑到出) */
#define ESHINE_MAX_MEM    4
#define ESHINE_MAX_DEV    5

/* 仿真设备类型(设备表化:mmio_dispatch 按 dev 分发) */
#define VM_DEV_VUART  1UL
#define VM_DEV_VIRTIO 2UL
#define VM_DEV_VGICD  3UL             /* 第十二站:vGIC distributor 窗口 */
#define VM_DEV_VGICR  4UL             /* 第十二站:vGIC redistributor 窗口 */
#define VM_DEV_VIRTIO_NET 5UL         /* 站58:virtio-net 窗口(回环后端) */

enum vm_state {
    VM_INIT,
    VM_CREATED,
    VM_RUNNING,
    VM_PAUSED,
    VM_TEARDOWN,
    VM_DEAD,
    VM_STATE_MAX,
};

/* 实体内嵌(静态全量,spec §2):槽位生命周期即 VM 生命周期。
 * 分配器落地后只需把内嵌数组换成指针,builder 与命令层不动。 */
struct eshine_vm {
    volatile enum vm_state state;
    u64 vmid;                          /* VTTBR.VMID(8-bit) */
    u32 n_mem, n_dev;
    struct vcpu       vcpus[ESHINE_MAX_VCPUS];
    struct mem_region mem[ESHINE_MAX_MEM];
    struct vm_device  devices[ESHINE_MAX_DEV];
    struct vuart      vu;                    /* 仿真串口实例(EMULATED 设备的模型态) */
    struct virtio_mmio virtio;               /* virtio-blk regs(磁盘数据在 virtio.c 静态区) */
    struct virtio_net vnet;                  /* 站58:virtio-net regs(回环后端) */
    struct vgic       vgic;                  /* vGIC 状态(随 VM 生命周期,不跨 create) */
    struct vm_space   space;
};

const char *vm_state_name(enum vm_state s);
bool vm_transition(struct eshine_vm *vm, enum vm_state next);
void vm_state_demo(void);

/* 生命周期 API(命令层):用户错误礼貌拒绝(打消息返回 -1),
 * vm_transition 内部表外转换仍 panic(默认拒绝核心不变)。 */
int  vm_create(u32 id);
int  vm_start(u32 id);           /* 异步启动:置 RUNNING 立即回 */
struct vcpu *vm_vcpu(u32 id);         /* id -> vcpu(console owner 用) */
struct vcpu *vm_vcpu_idx(u32 id, u32 vidx);  /* 站19D:(id,vidx) -> vcpu */
struct eshine_vm *vm_of_vcpu(struct vcpu *v);   /* vcpu -> 所属 VM(mmio 分发用) */
u64 vm_slot_lock(u32 id);
void vm_slot_unlock(u32 id, u64 flags);
struct vcpu *vm_vtimer_runnable_owner(u32 cpu); /* 站28:本核 vtimer 归属的可跑业主
                                                 * (27 宿主语境第四类活火判据) */
u64 vm_ipa_to_pa(const struct eshine_vm *vm, u64 ipa, u64 size);  /* 静态翻译(virtio/vuart 设备数据面) */
int  vm_kill(u32 id); /* 0 = accepted, completion is published as VM_DEAD */
void vm_list(void);
bool vm_guest_ram_contains(u64 pa, u64 len);
void vm_dbg_dump(void);
void vm_s2_ram_dump(u32 id);
int vm_net_configure(bool enabled);
int vm_xvm_acl(u32 id, u32 on);
u64 vm_quanta_of(u32 id);            /* 站55:per-VM 泵量子会计 */
u64 vm_preempts_of(u32 id);          /* 站56:per-VM 抢占会计 */
void vm_preempt_tick(u32 id);        /* Common pump exit only. */
void vm_trail_dump(u32 n, int cpu_f); /* 站56:n 条+可选 cpu 过滤 */       /* 站54:safeshm 窗 fail-closed 门 */             /* 站53:per-VM mdscr 槽倾倒(隔离判据) */
u32 vm_vcpu_count(u32 id);           /* 站二十:槽位真实 vCPU 数(泵/扫描 vi 封界) */
void vm_rx_dump(void);
void vm_trail_dump(u32 n, int cpu_f);   /* 站56:n 条+可选 cpu 过滤 */         /* 站20 立案/站25C 带参:事件迹环
                                      * 最后 n 条(0=全量;[41] 探针) */
void trail_add(u32 ev, u64 a, u64 b);              /* 站20:RX 链两域现场(取证) */

#endif /* ESHINE_VM_H */
