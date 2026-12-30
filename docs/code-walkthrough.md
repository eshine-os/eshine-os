<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 Julian Chu -->

# eshine-os 代码走读：从第一条指令到 `run /bin/hello`

> 基线：`ce872e3`（2026-12-20，`master`），QEMU `virt`（Cortex-A57 / GICv3 / 4 vCPU / 512 MiB），
> QEMU 10.2.1 实测（8.2.2 冒烟同样通过）。
> 本文按执行顺序把 EL2 引导、VM 生命周期、EL2↔EL1 切换、VM0 RTOS 启动与 EL0 用户程序运行串成一条链。
> 行号以基线提交为准；代码演进后以函数名为准定位。

## 目录

1. [实测证据与复现](#1-实测证据与复现)
2. [构建产物与地址地图](#2-构建产物与地址地图)
3. [第一条指令：EL2 入口](#3-第一条指令el2-入口)
4. [EL2 初始化](#4-el2-初始化)
5. [宿主 shell 与 VM 生命周期](#5-宿主-shell-与-vm-生命周期)
6. [EL2↔EL1 边界：帧、向量与陷阱](#6-el2el1-边界帧向量与陷阱)
7. [中断、定时器与 vGIC](#7-中断定时器与-vgic)
8. [VM0 RTOS：从 EL1 入口到 `rtos>`](#8-vm0-rtos从-el1-入口到-rtos)
9. [最终运行：`run /bin/hello` 全链路](#9-最终运行run-binhello-全链路)
10. [外围模块与验证体系](#10-外围模块与验证体系)
11. [走读检查点](#11-走读检查点)

---

## 1. 实测证据与复现

[macOS/Ubuntu · Bash] 从仓库根目录执行：

```bash
# 1. 增量构建三个镜像：eshine.elf / rtos.bin / guest2.bin
make -j"$(nproc)"

# 2. 启动 QEMU（最小环境不需要 Linux 6.6 镜像）
./scripts/run_qemu.sh

# 3. 冒烟门禁（宿主启动 + EL2 MMU + VM 生命周期 + VM0 启动）
make verify-fast
```

在 `hypervisor>` 提示符下手工完成 VM0 演示：

| 提示符 | 输入 | 期望观察 |
|---|---|---|
| `hypervisor>` | `vmcreate 0` | `vm0: CREATED (ram 0000000050000000, entry 0000000040000000)` |
| `hypervisor>` | `vmrun 0` | 等待 `[vm0] init: inittab processed` |
| `hypervisor>` | `vmconsole 0` | `console -> vm`，随后出现 `rtos>` |
| `rtos>` | `run /bin/hello` | `musl: hello from /bin/hello pid=2` 与 `run: exited code=0` |
| `vmconsole` | `Ctrl-]` | `console -> host (escape)`，回到 `hypervisor>` |
| `hypervisor>` | `vmstat` | `[0] VM_RUNNING` |

退出 QEMU：`Ctrl-A` 然后 `x`。

冒烟结果（基线 `ce872e3` 实测）：

```text
verify: suite=smoke gates=4 partial=False
  [01.host.boot] ... PASS
  [02.host.mmu] ... PASS
  [05.host.vm_lifecycle_gate] ... PASS
  [06.rtos.boot] ... PASS
RESULT PASS gates=4 pass=4 fail=0 skip=0 blocked=0 flaky=0 red=[] duration=11.2s
```

启动日志的关键行（依次出现）：

```text
early: uart polling ready
eshine-os 27.04-dev (EL2) @ QEMU virt
[00:00:00.011,512] <inf> boot    : log core up, mods=2
psci cpu_on (1) -> 0000000000000000
cpu1: online (psci cpu_on)
...
vm0: CREATED (ram 0000000050000000, entry 0000000040000000)
vm0: entering EL1 via stage-2 (non-identity map)
[vm0] eshine-rtos 27.04-dev @EL1 via stage-2 (vuart @trap)
[vm0] rtos: up (eshine-rtos 27.04-dev) 32-prio bitmap, tick 100Hz
[vm0] cpu1: online (rtos psci) gicr1_en=134217729
[vm0] srv: pm bound stdio, ramfs files=15
[vm0] init: inittab processed
```

---

## 2. 构建产物与地址地图

`Makefile` 默认目标生成三个镜像（`Makefile:50`）：

| 产物 | 角色 | 装载位置 | 链接 VA |
|---|---|---|---|
| `eshine.elf` | EL2 hypervisor | QEMU `-kernel`，PA `0x40200000` | `0x40200000`（`linker.ld:15`） |
| `rtos.bin` | VM0 RTOS | QEMU loader 写入 PA `0x50000000` | `0x40000000`（`rtos/linker.ld:33`） |
| `guest2.bin` | VM1 测试 guest | QEMU loader 写入 PA `0x51000000` | IPA `0x40000000` |
| Linux `Image` + initramfs（可选） | VM2 | PA `0x58080000` / `0x5C000000`（`scripts/run_qemu.sh`） | IPA `0x40080000` |

关键布局（`hypervisor/platform/qemu_virt.h` 与 `guest/include/ipa.h`）：

- 宿主 RAM：`0x40000000`–`0x5FFFFFFF`（512 MiB）。
- VM 物理背板互不重叠：VM0 `0x50000000`（16 MiB）、VM1 `0x51000000`（16 MiB）、XVM 共享窗 `0x52000000`（2 MiB）、VM2 `0x58000000`（128 MiB）。`vm_cfg.c` 用 `_Static_assert` 固定对齐、不重叠、入口落在 RAM 内、XVM 默认拒绝等约束（`vm_cfg.c:76-261`）。
- 每个 VM 看到的 IPA 统一从 `0x40000000` 起；设备 MMIO（UART `0x09000000`、GICD `0x08000000`、GICR `0x080A0000`、Virtio `0x0A000000`…）在 Stage-2 里**故意不映射**（`S2_ATTR_EMULATED`，`arch/arm64/include/mm.h:14`），访问即陷入 EL2 模拟。
- EL2 链接脚本按权限切段（`linker.ld:6-42`）：`.text` R-X、`.rodata` R--、`.data/.bss` RW-，镜像末尾单独保留 `0x409ff000` 页给 `reboot_record`。
- VM0 链接脚本同理（`rtos/linker.ld`）：`.user` 放在 `0x40200000`，内核在 `0x40000000`，且 `.user` 与 `.user.data` 分页对齐，支撑用户态 R-X / RW- 的 W^X 隔离。

---

## 3. 第一条指令：EL2 入口

QEMU `-kernel` 跳到 `hypervisor/arch/arm64/start.S:7` 的 `_start`：

```asm
_start:
    mrs x0, CurrentEL
    and x0, x0, #0xc
    cmp x0, #0x8                ; 必须运行在 EL2
    bne 1f
    ; 只有 boot CPU（MPIDR aff0 == 0）清 BSS
    msr tpidr_el2, xzr          ; 早期把 TPIDR_EL2 当 CPU 号
    msr daifset, #0xf           ; 全程关中断
    ; 清 __bss_start..__bss_end
    ldr x0, =el2_vector_table
    msr vbar_el2, x0            ; 装 EL2 异常向量
    ldr x0, =__stack_top
    mov sp, x0                  ; CPU0 使用 16 KiB 主栈
    bl  early_uart_puts         ; 轮询 UART 打印 "early: uart polling ready"
    b   main
```

这一步发生在 MMU、console、GIC 初始化之前；`early: uart polling ready` 是启动日志的第一行。

从核入口在同文件 `start.S:51` 的 `secondary_entry`：PSCI `CPU_ON` 带 context id（1..3）进入，校验 `MPIDR` 亲和性，按 CPU 号分配 `secstack` 栈顶（CPU2 退 `0x1000`、CPU3 退 `0x2000`），置 `TPIDR_EL2=CPU号`，跳 `secondary_main`（`kernel/smp.c:13`）。

异常向量表 `hypervisor/arch/arm64/vectors.S` 共 16 项，实际实现：

- Current EL SP_ELx：sync → `el2_sync`，irq → `el2_trap`；
- Lower EL AArch64：sync → `el1_trap`，irq → `el2_trap_guest`，SError → `el1_serror_entry`；
- 其余全部进入 `el2_unexpected`（打印 ESR/ELR + backtrace 后 WFI）。

---

## 4. EL2 初始化

### 4.1 `main()` 顺序（`hypervisor/kernel/main.c:59`）

```c
void main(void)
{
    el2_mmu_init();      // EL2 Stage-1 MMU + W^X
    console_init();      // 宿主控制台（PL011 轮询 + 锁）
    gicv3_init();        // 宿主 GICv3 分发器/重分发器
    timer_init();        // CNTHP_EL2 100 Hz 宿主 tick
    sched_frt_init();    // 分区调度预算表
    vcpu_init();         // cptr_el2 = 0（不陷入 FP/SIMD）
    console_puts(banner);
    __asm__("msr daifclr, #2");
    for (cpu = 1; cpu < 4; cpu++) smp_boot_secondary(cpu);
    // 等 sched_cpu_up[1..3]，超时上限 cntfrq/2（0.5 s）
    shell_run();
}
```

### 4.2 EL2 Stage-1 MMU（`arch/arm64/mm/el2_mmu.c`）

- `el2_mmu_build_tables()`（`:57`）建静态页表：
  - 设备窗（GICD/UART/Virtio）在设备 L1 槽内用 2 MiB block，属性 `Device + RW + XN`；
  - RAM 区按 2 MiB block 映射；**只有覆盖 EL2 镜像的那个 2 MiB 块拆到 L3 4 KiB 页**（`:86-105`），按链接符号逐页设权限：
    - `__text_start..__text_end` → `NORMAL, RO, inner-share, AF`（可执行不可写）
    - `__rodata_start..__data_start` → `RO + XN`
    - 其余数据/BSS/栈 → `RW + XN`
- `el2_mmu_init()`（`:116`）写 `MAIR_EL2 / TCR_EL2 / TTBR0_EL2`，清 `SCTLR_EL2.A/WXN`，置 `M|C|I`（`A=0` 允许非对齐访问，兼容 QEMU 8.2.2 与 10.2+）。这是 39 位 VA 恒等映射。
- 从核在 `secondary_main()` 中再次调用 `el2_mmu_init()`（表已由 CPU0 建好，只做本核使能）。
- `el2_mmu_walk()` / `el2_mmu_dump()` 支持 shell 命令 `el2mmu` 和门禁 `02.host.mmu` 的软件页表走查。

### 4.3 从核上线（`kernel/smp.c:13`）

`secondary_main(cpu)`：`cntvoff_el2=0` → 装 `VBAR_EL2` → `el2_mmu_init()` → `gicv3_secondary_init(cpu)` → `timer_init()` → 打印 `cpuN: online (psci cpu_on)` → 置 `sched_cpu_up[cpu]=1` → 解 IRQ → 进入 `pump_cpu(cpu)`（无事可做时 `wfe`）。

### 4.4 宿主定时器（`drivers/timer.c`）

每个参与调度的核用 `CNTHP_CVAL_EL2` 选择最近的周期 Tick、等待中的 vCPU 定时器和独立预算截止点。周期 Tick 与 FRT 帧共用物理计数器原点，仅 CPU0 的周期 Tick 推进全局 `ticks`。提前触发只重新检查当前有效状态，不持有旧 VM 的指针。

`4c` 和 `8c` 沿用每 VM 一份 Legacy FRT 预算。`12c8g` 中 VM0.vCPU0 与 VM1.vCPU0 共享 CPU0，每 100 ms 分别分配 50、40 ms。VM0.vCPU1 独占 CPU3，只记账不限流。VM2 的两个 vCPU 各分配 90 ms。`vmstat` 的 `vmN:` 行在该配置表示 vCPU0，其他 vCPU 单列，`dedicated` 行的零预算表示不限流。

---

## 5. 宿主 shell 与 VM 生命周期

### 5.1 shell 主循环（`kernel/shell.c:627`）

`shell_run()` 是 CPU0 的宿主主循环：

- 有键输入时做行编辑；`Ctrl-]`（0x1d）退出 vmconsole，`Ctrl-^`（0x1e）前缀快捷切 VM；若当前有 `sched_console_owner`，字节转发给该 VM 的 vUART RX 队列并唤醒其 vCPU；
- **没有输入时调用 `sched_pump()`**（`shell.c:719`）——宿主 vCPU 在 shell 空闲时被泵起。

`dispatch()`（`shell.c`）按命令分派：

- `vmcreate <id>` → `vm_create(id)`
- `vmrun <id>` → `vm_start(id)`
- `vmstat` 查看所有槽位和调度统计，`vmstat <id>` 查看单个 VM 的核绑定、预算和退出计数。
- `loglevel` 列出全局和模块日志级别，`loglevel [<module>] <level>` 设置级别。
- `vwdg` 查看看门狗状态，`vwdg <id>` 启用或刷新一秒看门狗，`rebootlog` 查看恢复记录。
- `vdev` 查看设备统计，`vdev test` 执行自检，`vdev con <vm> <port> <msg>` 注入控制台输入。
- `vmconsole <id|host>`、`vmkill`、`vmreset`、`vmpause`、`xvmacl`、`vmtrail`、`el2mmu` 等。

### 5.2 固定几何（`kernel/vm_cfg.c`）

| VM | vCPU 数 | 宿主 CPU 绑定 | RAM PA | RAM 大小 | 入口 IPA | DTB 偏移 |
|---|---|---|---|---|---|---|
| VM0 RTOS | 2 | pCPU0、pCPU3 | `0x50000000` | 16 MiB | `0x40000000` | `0xF00000` |
| VM1 test guest | 1 | pCPU0 | `0x51000000` | 16 MiB | `0x40000000` | `0xF00000` |
| VM2 Linux | 2 | pCPU1、pCPU2 | `0x58000000` | 128 MiB | `0x40080000` | `0x7F00000` |

`vm_descs[]`（`vm_cfg.c:263`）把上述布局、设备 IPA 列表、XVM 资格与默认 ACL 固化在只读数据里，无动态分配。

### 5.3 `vmcreate 0`（`kernel/vm_life.c:106` `create_reserved`）

`manage_slot()`（`:351`）先拿 per-slot 自旋锁、标 `reserved=true`，再在锁外执行重活（注释明确：临界区里不跑 guest、设备清理或控制台输出）。

1. 重置 virtio/vsock/console/rng 与 FRT 预算；填 `vm->mem[0]`：IPA `0x40000000` → PA `0x50000000`，16 MiB，normal；VM0/VM1 在允许 XVM ACL 时再追加 2 MiB 共享窗（IPA `0x41200000` ↔ PA `0x52000000`）。
2. 填基础设备与可选 virtio 设备，全部 `S2_ATTR_EMULATED`：Stage-2 留洞，靠陷阱模拟。
3. 校验 DTB 魔数 `0xd00dfeed`、长度上限 64 KiB，拷到 `ram_pa + dtb_off`。
4. `vuart_init`、virtio 清零、`vgic_reset(nframes = n_vcpu)`。
5. 初始化 vCPU 帧：
   - vCPU0：`pc = 0x40000000`、`sp = 0x40200000`、`pstate = 0x3C5`（EL1h、DAIF 全屏蔽）、`gprs[0] = DTB IPA = 0x40F00000`；
   - vCPU1：`wait_state = 1`，等待 guest 侧的 PSCI `CPU_ON`。
6. `stage2_build()`（`arch/arm64/mm/stage2.c:29`）：
   - `pgd[0]` → `l2_dev`，`pgd[1]` → `l2_ram`；
   - RAM 按 2 MiB block 写入 `l2_ram`（`DSC_MAP` 带 `AF=1`、`SH=inner`、memattr）；
   - 非模拟设备按 4 KiB 页写 `l3_dev` 并强制 `XN`；`S2_ATTR_EMULATED` 直接跳过留洞；
   - `vttbr = pgd | (vmid << 48)`。
7. 状态机 `VM_INIT → VM_CREATED`（`allowed[][]` 表默认拒绝未列出迁移，`vm_life.c:73-80`），打印 `vm0: CREATED (ram 0000000050000000, entry 0000000040000000)`。

### 5.4 `vmrun 0`（`kernel/vm_life.c:268` `start_reserved`）

- 仅允许 `CREATED` / `PAUSED`；VM2 额外检查入口 `+0x38` 的 arm64 Image 魔数 `0x644d5241`（"ARMd"），缺失时提示运行 bootstrap。
- 非恢复启动：清 `SCTLR_EL1.M`（让 guest 自己开 Stage-1 MMU），对目标 VMID 执行 `vcpu_flush_tables(vttbr)`（`tlbi vmalls12e1is`）。
- 打印 `vm0: entering EL1 via stage-2 (non-identity map)`。
- `publish_slot()`：`VM_CREATED → VM_RUNNING`、`generation++`、清空事件计数、`dsb ishst; sev`。

### 5.5 vCPU 泵与进入 guest

- `sched_pump()`（`vm_sched.c:475`）负责 CPU0（shell 空闲时驱动）；`pump_cpu()`（`:560`）跑在 CPU1/2/3。二者都以 `pump_run_vcpu()`（`:422`）为核心。
- `run_admitted()`（`vm_sched.c:220`）：
  1. 检查 VM 状态和 `sched_frt_admit(id, vi, ...)` 的准入结果。时间片为 20 ms，Legacy FRT 按 VM 记账，独立预算按 vCPU 记账，独占核跳过预算限制。
  2. 若 vCPU 在 `wait_state==1`，检查待注入中断（SGI/SPI/vGIC LR/UART RX/virtio/net/timer 到期）；无事件则返回 false。
  3. 设 `slice_left = min(剩余预算, 20 ms)`；关 IRQ 后 `vgic_vcpu_load(v)`、注入挂起中断、装 `VMPIDR/FP/VBAR/CPACR/TCR/TTBR0/SCTLR_EL1`、最后装 `CNTV_CVAL_EL0/CNTV_CTL_EL0`，发布 `timer_owner[cpu]` 与 `generation`，`sched_frt_enter(id, vi)`，再调 `vcpu_run()`。
- `vcpu_run()`（`vcpu.c:28`）：写 `VTCR_EL2`（4 KiB 粒度、32 位 IPA）、`VTTBR_EL2`（变化时 `tlbi vmalls12e1is`）、`HCR_EL2 = RW|TSC|TWI|AMO|IMO|VM`、`MDCR_EL2 = 0x200`，再 `vcpu_enter_guest(v)`。
- `vcpu_enter_guest()`（`vcpu_entry.S:131`）把宿主 `x19-x28/sp/lr` 存入 `vcpu.host_ctx`（偏移 272..352），跳 `trap_resume`（`:84`）：恢复 `SP_EL1`、`SP_EL0`、`TPIDR_EL1`、`ELR_EL2`、`SPSR_EL2`、`x1-x30`、最后 `x0`，`eret` 进入 EL1 `0x40000000`。

---

## 6. EL2↔EL1 边界：帧、向量与陷阱

`struct vcpu` 前 432 字节是与汇编写死的 ABI，`kernel/include/vcpu.h:60-71` 用 `_Static_assert` 固定 `tpidr_el1 @432`、`idx @1032` 等偏移。

### 6.1 陷入保存

- `el1_trap`（`vcpu_entry.S:64`，Lower EL sync）：`save_guest_frame`（`:7`）把 `x0-x30 / sp_el1 / sp_el0 / tpidr_el1 / elr_el2 / spsr_el2` 写入 `cur_vcpus[tpidr_el2]`，并把 `SP_EL2` 重置到 `excp_stacks[cpu]` 栈顶（陷阱处理不回退宿主栈）；顺带检测 `SP_EL1` 是否落在 trampoline 窗口，作为栈指针漂移探针；随后进 C `el1_sync`。
- `irq_entry.S` 中的 `el2_trap` 和 `el2_trap_guest` 共用 `SAVE_IRQ_FRAME` 和 `RESTORE_IRQ_FRAME`，在 256 字节异常栈帧中保存和恢复 x0～x30。若 `el2_irq_guest()` 请求抢占，`preempt_save_frame` 将现场（含偏移 432 的 `TPIDR_EL1`）写入 `vcpu`，随后通过 `vcpu_exit()` 退出。正常返回时执行 `eret`。
- `el1_serror_entry`（`vcpu_entry.S:56`）：`save_guest_frame serror=1`；没有当前 guest 时保留 EL2 致命诊断路径。

### 6.2 `el1_sync` 分派（`kernel/exceptions.c:304`）

按 `ESR_EL2.EC` 分支：

| EC | 含义 | 处理 |
|---|---|---|
| `0x16` imm=1/2/4/5 | HVC #1/#2/#4/#5 | 退出 VM / yield / 释放控制台 / 查询是否前台 |
| `0x16` imm=0 或 `0x17` | SMCCC/PSCI | `smccc_dispatch`（`exceptions.c:233`）：VERSION、CPU_ON（配置 guest vCPU1 并 `sched_poke_cpu`）、CPU_OFF、AFFINITY_INFO、SYSTEM_OFF/RESET、CPU_SUSPEND；其余返回 `~0` |
| `0x18` | EL1 系统寄存器陷阱 | `ICC_SGI1R_EL1` 写路由到该 VM 的软件 vGIC 并唤醒目标 vCPU；`MDSCR_EL1` 存每-vCPU 字段；`CNTP_*` 交 `cntp_sysreg_handle`；调试/PMU 寄存器读 0 写忽略（`op0=2,op1=0,crn<=2` 与 `op0=3,op1=3,crn=9/14`）；其余 `guest_fault` |
| `0x24` | MMIO 模拟 | `mmio_dispatch`（`kernel/mmio.c:19`） |
| `0x01` | WFI | 半行控制台缓冲 50 ms 自动 flush，置 `VCPU_WAIT` 退出 |
| 其他 | guest 故障 | `guest_fault`（`exceptions.c:195`）：打印 ESR/FAR/HPFAR/pc/sp/x0-x3，终态退役该 VM |

`mmio_dispatch` 由 `HPFAR_EL2<<8 | FAR_EL2&0xFFF` 还原 IPA，在 `vm->devices[]` 中找模拟设备（vUART、virtio blk/net/rng/con/vsock、vGICD、vGICR），完成读写后 `pc += 4` 并 `resume_or_preempt()`。

`resume_or_preempt()`（`exceptions.c:182`）先 `sched_frt_charge()` 计费；时间片耗尽或 VM 非 `RUNNING` 时置 `VCPU_PREEMPT` 并 `vcpu_exit()`，否则 `trap_resume()` 直接回 guest。

### 6.3 退出路径

`vcpu_exit()`（`vcpu.c:49`）：`vgic_mi_disarm` → `HCR_EL2=HCR_EL2_HOST` → `MDCR=0` → `VTTBR=0` → 解 IRQ → `vcpu_return_host` 恢复宿主 `x19-x28/sp/lr`，返回 `vcpu_run()`。

`run_admitted()` 随后保存 `CNTV_CTL/CVAL`、`SCTLR/TTBR0/TCR/VBAR/CPACR_EL1`、`vgic_vcpu_save`、`fpsimd_save`，按退出原因记账（PREEMPT/WAIT/YIELD/RESET/FAULT/EXIT）。`pump_run_vcpu()` 把非 PREEMPT 退出上升为状态迁移：YIELD → `VM_PAUSED`，其余 → `VM_TEARDOWN`；所有 active vCPU 排空后 `vm_finish_drain()` 重建或退役（VM1 故障隔离与看门狗恢复的骨架）。

---

## 7. 中断、定时器与 vGIC

- **宿主 IRQ**（`exceptions.c:40` `el2_irq_host`）：
  - PPI 26 = `CNTHP`，按实际周期记账并检查本核等待者，只有周期 Tick 扣时间片；
  - PPI 27 = `VTIMER`：虚拟定时器注入/回收（`sched_vtimer_recall`）；
  - PPI 25 = 维护中断：`vgic_mi_disarm`。
- **guest IRQ**（`exceptions.c:95` `el2_irq_guest`）：定向唤醒 SGI 使目标核返回调度器处理待注入中断。PPI 26 在时间片用尽、预算耗尽或有等待者到期时触发 `VCPU_PREEMPT`；PPI 27 把定时器中断注入当前或目标 vCPU 的 list register；IRQ 后若 VM 状态非 `RUNNING` 也抢占退出。
- **vGIC**（`drivers/vgic.c`）：软件模拟 GICD/GICR 寄存器、每 vCPU list registers 与软件 pending 队列（SGI/SPI），通过 `ICH_*_EL2` 注入。SPI 号表见 `drivers/include/gicv3.h`：33 UART、35 virtio、36 vnet、37 ext、38 rng、39 vcon、40 vsock。
- **模拟设备**：`vuart.c` 把 guest PL011 写转成宿主控制台输出（非 console owner 时加 `[vm0] ` 前缀；`vmconsole` 接管后为裸字节），RX 走环形队列并注入 SPI 33；`drivers/virtio/` 下的块设备、网络、RNG、console、vsock 共用 `virtio_mmio.c` 处理寄存器读写，各自处理队列通知、设备复位和配置空间。`virtio_selftest.c` 提供跨设备自测；`vwdg.c` 看门狗；`cntp.c` 模拟每-vCPU 物理定时器。
- **VM2 外设回收**（`virtio_host.c`）：QEMU legacy virtio-mmio 磁盘和外网卡归 EL2，VM2 通过模拟前端收 SPI 35/37。EL2 轮询物理队列，DMA 只使用 EL2 静态队列和缓冲区。最后一个 vCPU 退出且槽位仍被保留时，断开私网、清外网前端并复位两个后端，读回设备状态和中断状态均为零后，屏蔽对应物理 SPI、清除 pending 并检查 enabled/pending/active 均为零，才允许复用队列。暂停保留设备。复位未确认时保留缓冲区并拒绝重新挂载，磁盘传输超时后本次宿主运行期间禁止重启 VM2，避免切到 RAM 盘。
- **QEMU IRQ 和 DMA**：virt 的 32 个 MMIO 槽按地址每 0x200 字节对应一个物理 INTID（48～79）。物理 IRQ 保持屏蔽，虚拟中断由前端独立产生。每条物理队列只允许一个在途请求，完成时校验 used 索引增量、链头和传输长度。QEMU 8.2.2 的 virt 开启 SMMUv3 和 ITS 后，DT 中的 `iommu-map` 属于 PCI 主桥，未覆盖这些 virtio-mmio 槽。
- **直通边界**：通用 VM 描述符拒绝物理 MMIO 和分配给本 VM 的 DMA stream。QEMU 双 Linux NVMe 直通专项通过 `ESHINE_IO_LINUX` 启用，由 `io/linux.c` 管理 SMMU 和 ITS 绑定。真机需按具体设备实现 IRQ 屏蔽与清除、停 DMA、SMMU 映射撤销和复位确认，才能放开对应配置。
- **轨迹环**（`vm_sched.c:82-162` 一带）：16384 项静态环，`trail_add()` 记录事件/CPU/时间戳；shell `vmtrail` 查看。

---

## 8. VM0 RTOS：从 EL1 入口到 `rtos>`

### 8.1 第一段（`rtos/arch/arm64/start.S` → `rtos/kernel/rt_main.c:219` `guest_main`）

1. `rtos/arch/arm64/start.S` `_start`：清 BSS → `sp=__stack_top` → `VBAR_EL1=guest_vectors` → `guest_main`。
2. `guest_main`：
   - `TPIDR_EL1=0`；`rt_mm0_init()`（`rt_mm0.c:42`）：建内核页表——设备 2 MiB block 仅 EL1 + XN；RAM 块 0（内核）仅 EL1 + UXN；块 2–5（页池）仅 EL1 + PXN；块 7（DTB）只读；**块 1（`0x40200000` `.user`）与块 6（mmap 窗）留空，由各进程自己的页表填充**；块 9 共享窗仅 EL1 + UXN + PXN。TCR 为 4 KiB 粒度、39 位 VA，开 `SCTLR_EL1.M/C/I`。
   - `rt_syscall_init()`：初始化任务池与 100+ 条 Linux 兼容系统调用表（`rt_syscall.c:58`，x8 选号）。
   - `uart_pl011_init` 后打印 banner：每次 PL011 MMIO 访问都触发 EL2 `mmio_dispatch` → `vuart`，所以宿主看到 `[vm0] eshine-rtos ... @EL1 via stage-2 (vuart @trap)`。
   - `gic_dist_init()`（vGIC 模拟）、`rt_blk_boot()`（virtio-blk 模拟）、`fdt_check()`（读取 EL2 传入的 DTB，x0 指向 `0x40F00000`）、开 FP（`cpacr_el1`）。
   - `rt_timekeeper_init()` / `rt_hrtimer_init()`：读 `CNTFRQ`，建每 CPU 高精度定时器堆。
   - **关键顺序**：先 `rt_task_prepare_el0("shell", rt_shell_task, NULL, 5, ustack)` 并 `rt_proc_boot_shell()`（建进程、ASID 1、映射 `.user` 页），再建 heartbeat（prio 10）、`rt_xvm_boot()`、`rt_cpart_init()`、`rt_srv_boot()`。注释明确：首个调度让给 PM，等 stdio 绑完再让 shell 开文件（`rt_main.c:245-248`）。
   - 注册 VTIMER/IPI/UART IRQ、`rt_vtimer_cpu_init()`，打印 `uart irq on` / `virtio blk on` / `rtos: up ... tick 100Hz`。
   - PSCI `CPU_ON`（HVC #0）拉起第二个 vCPU → EL2 配置 vCPU1 并 `sched_poke_cpu(3)`；CPU3 从 `rtos_secondary_entry`（`vec.S:618`）进入 `rtos_secondary_main`：建 idle1、`rt_vtimer_cpu_init`、打印 `cpu1: online (rtos psci) gicr1_en=...`。
   - `gic_guest_enable()` 后进入 `rt_idle_loop()` → `rt_sched()`。

### 8.2 调度与上下文切换（`rtos/kernel/rt_sched.c` 与 `rtos/arch/arm64/vec.S`）

- 任务池静态分配（`rt_task.c`）；每个任务有内核栈和一个 **272 字节标准帧**：`[ELR, SPSR, x0, pad, x1..x30]`（`vec.S:3-6`），ELR 决定恢复点。
- `rt_sched()`（`rt_sched.c:365`）**从选择到切换全程关 IRQ**：`rt_pick_ready()` 用 32 优先级位图取最高者；`next == cur` 直接返回；否则 `rt_switch_to()`（`vec.S:563`）压帧 → `RT_SWITCH_BOOKKEEP` 校验栈指针在任务栈区间、保存/恢复 `TPIDR_EL0`（TLS）、按 FP owner 惰性开关 `CPACR_EL1`、切换 `TTBR0_EL1`（`ASID<<48 | L0`，0 则回落 `rt_mm0_l0`）→ 弹帧 `eret`。
- 100 Hz vCPU 定时器 → `rt_irq_dispatch` → `rt_vtimer_isr()`（`rt_timer.c:367`）：弹出到期高精度定时器、累加 `rt_ticks`、`rt_tick_bookkeep()`（`rt_sched.c:428`）做睡眠唤醒、时间片递减、高优先级抢占标记与分区计费。
- EL1→EL0：`rt_frame_init_el0()`（`vec.S:550`）把 ELR 设为用户入口、SPSR=0（EL0t）、x0=arg、记录用户栈；`RT_EL0_RET` 恢复双栈指针后 `eret`。
- EL0 系统调用（`vec.S:525` `guest_el0_sync`）：`RT_EL0_ENTER` 切内核栈 → EC=0x15（SVC）走 `rt_syscall_dispatch()`（`rt_syscall.c:184`，处理 `-ERESTARTSYS` 重启语义与信号投递）；否则 `rt_el0_fault()`（`:217`）：EC=0x07 走 FP 惰性陷阱，翻译缺页走 `rt_pfault()`（VMA 查表、页池分配、填 PTE、`tlbi vmalle1is`），其余致命退出（退出码 139）。
- 用户指针访问统一经 `sys_access_ok()`（只放行 `0x40200000` / `0x40C00000` / `0x41000000` 三个 2 MiB 窗）+ `.ex_table` 兜底的 `rt_copy_from_user/to_user`。
- 进程隔离（`rt_as.c`）：每进程独立 L0/L1 与池化 L2；ASID 位图 1..15；`rt_proc_create()`（`:347`）建表，`as_fault_page()` 按 VMA 按需映射并校验 EXEC/WRITE 权限；`rt_proc_exit()`（`:986`）清页表、释放页引用与 ASID。

### 8.3 服务模型：PM / tty / ramfs

- fd 为 `{coid, ocb}` 三元组，`open/read/write/close` 是发往服务器的三段消息（Send-Recv-Reply）；通道与命名在 `rt_msg.c`。
- `rt_srv_boot()`（`rt_fsrv.c:1464`）启动 `ttysrv`（挂名 `/dev/tty`）、`pm`、ramfs 服务器。`srv_pm()`（`:725`）把 shell 的 fd 0/1/2 绑到 `/dev/tty`，随后打印 `srv: pm bound stdio, ramfs files=15`。
- `sys_read/sys_write`（`sys_fs.c:6/52`）：控制台 fd 查 UART 环形队列（空则 `rt_block_rx()` 等 RX 中断）；其他 fd 经 `rt_fd_read_file/rt_fd_write_file` 发消息到对应服务器。
- ramfs 是内核只读段内嵌 CPIO（`rtos/fs/ramfs.S` 通过 `.incbin` 引入构建期由 `tools/image/gen_ramfs.py` 生成的 `build/<board>/<profile>/ramfs.cpio`），文件内容只经消息送达用户态。
- `rt_shell_task()` 解析 `/etc/inittab`，随后从标准输入读取命令。`run <path>` 经 `cmd_run()` 进入 `cmd_run_args()`。

### 8.4 从控制台输入追到前台进程

本节按 `bbbe09e` 静态核对。启动日志里出现 `[vm0] rtos>` 只能说明 VM0 已输出提示符。先看控制台切换回显，确认后续输入交给了哪个命令循环。

| 输入位置 | 入口 | 执行路径 |
|---|---|---|
| `hypervisor>` | `hypervisor/kernel/shell.c` | `edit_key()` 收行，`find_command()` 查 EL2 命令表 |
| `rtos>` | `rtos/user/rt_shell.c` | `rt_shell_task()` 收行，`shell_line()` 分发内建命令 |
| `ash>` | `cmd_bsh(NULL)` 启动的子进程 | 子进程执行 `/bin/busybox sh -i`，父进程在 `wait_program()` 中等待 |

前两个入口共用 `common/console_edit.h`，各自保存历史、光标和输入缓冲区。跟踪一次 `bsh` 时，注意区分三条路径。

1. **初始化与回收**。`init_run()` 登记 `respawn` 项，`cmd_initrespawn()` 显式启动并等待。`init_poll()` 在一条命令返回后非阻塞回收，不负责自动重启。交互子进程运行期间，父进程不会回到这个循环。
2. **权限**。`rtos/mm/rt_as.c` 中 `rt_proc_boot_shell()` 给内建进程 `CAP_ALL`。`rt_proc_fork_as()` 将子进程权限限制为父权限与 `CAP_USER` 的交集。能读取同一控制台不代表能执行相同的管理操作。
3. **中断**。`rtos/syscall/sys_proc.c` 中，控制台进程或已被标记的前台进程由主线程阻塞等待指定子进程时，才向该子进程传递 `console_waited`。等待任意子进程或非阻塞回收不会建立这条链。沿 `rtos/syscall/rt_syscall.c` 的 `sys_console_input()` 可追到 Ctrl-C 对前台程序的退出处理。

---

## 9. 最终运行：`run /bin/hello` 全链路

宿主在 `hypervisor>` 输入 `vmconsole 0`（`shell.c:259`）：`sched_console_owner = &vm0.vcpu0`，打印 `console -> vm`；之后每个字符经 `shell.c:673` 的 `vuart_rx_push` 进入 VM0 RX 队列并清除 vCPU 的 `wait_state`。

VM0 内部链路：

1. **shell 进程（EL0）**：`rt_shell_task` 中 `read(0)` → `sys_read` → 环形队列空 → `rt_block_rx()` 阻塞 → UART SPI 33 注入 → `rt_irq_dispatch` 调 `isr_uart` 收字节并 `rt_task_wake_all(RT_RX_BIT)` → shell 取到整行 `run /bin/hello`。
2. **fork**：`cmd_run_args` → `ux_spawn_exec("/bin/hello")`（`ux_elf.c:288`）→ `ES_NR_fork`：父进程拿子 pid 后阻塞等待；子进程进 `ux_exec()`（`ux_elf.c:142`）。
3. **打开文件**：`ux_exec` 执行 `fdopen("/bin/hello")` → 建立客户端 fd 表项并向 ramfs 服务器发 `OPEN` 消息取得 `ocb`；读 ELF 头校验 `\x7fELF`、AArch64（`0xb7`）、`ET_EXEC`，`phnum` 1..8。
4. **装载段**（`ux_elf.c:175-232`）：
   - 用户地址限制在 `0x40C00000..0x40E00000`（mmap 窗）；
   - 每个 `PT_LOAD`：先 `mmap` 一段 RW，**从 EL0 预写每个页首字节触发缺页**让内核 `rt_pfault` 建页（内核执行段的 uaccess 只在 EL0 缺页处理器覆盖范围内），再 `lseek` + `fdread` 拷入文件内容；
   - 非可写段用 `mprotect` 降为 `R-X`（W^X）；若代码段与数据段共享一页则明确拒绝。
5. **栈与 auxv**：`mmap` 8 页用户栈（`UX_STACK_HINT`）并预触；把 argv 字符串与 16 字节 `AT_RANDOM` 压到栈顶，写辅助向量块（`AT_PHDR/AT_PHNUM/AT_ENTRY/AT_PAGESZ` 等）。
6. **exec_setup**：`sys_exec_setup_impl()`（`rt_as.c:1013`）直接改写当前用户帧：`ELR=eh.entry`、`SPSR=0`、参数写入 x0 起、`SP_EL0=sp`；系统调用返回时 `eret` 落到 **musl `_start`**。
7. **musl hello 执行**：`printf` → `write(1, …)` → `sys_write`（控制台/tty 路径）→ `rt_puts_n` → PL011 MMIO → 触发 EL2 `mmio_dispatch` → `vuart_mmio_write` → 宿主 `console_puts` 输出（此时 console owner 为 vm0，不带 `[vm0] ` 前缀）。实测输出：
   ```text
   musl: hello from /bin/hello pid=2
   musl: fmt proof 6*7=42
   run: exited code=0
   ```
8. **exit**：`sys_exit` 标 ZOMBIE、清地址空间、唤醒等待中的父 shell；`wait4` 返回状态 0，shell 打印 `run: exited code=0` 并重新给出 `rtos> `。
9. 宿主按 **Ctrl-]**：`shell_run` 捕获 `0x1d` → `vuart_tx_flush`、清 `sched_console_owner` → 打印 `console -> host (escape)` 回 `hypervisor>`；`vmstat` 仍显示 `[0] VM_RUNNING`。

---

## 10. 外围模块与验证体系

- **VM1 测试 guest**（`guest/`）：独立裸机程序，`guest/vm1/main.c` 提供小命令台（SMC 后 PC 校验、vGIC/XVM 测试等）。`xvmacl 1 off` 演示撤权 → `vm_xvm_acl()` → `stage2_window_toggle()`（`stage2.c:87`，摘除 2 MiB 映射并按 `tlbi ipas2e1is` + `tlbi vmalle1is` 顺序刷新）→ VM1 再次访问触发 Stage-2 fault → `guest_fault()` 打印后退役该 VM（`VM_DEAD`），VM0 不受影响。
- **VM2 Linux**：`vm_cfg.c` 第 2 项（2 vCPU 绑 pCPU1/2，128 MiB，入口 IPA+`0x80000`，DTB 在 RAM 尾）；EL2 模拟 GIC/PL011/virtio-blk/net/rng/con/vsock；`scripts/build/build-linux.sh` 构建上游 6.6。
- **RTOS 其余子系统**：`rt_thr/rt_shm/rt_mq/rt_pipe/rt_sock/rt_udp/rt_blk/rt_xvm/rt_part/rt_crash/rt_ham/rt_log_be/rt_slog/rt_procfs` 等（与 `sys_proc/sys_mm/sys_ipc/sys_fs/sys_time` 系统调用实现配套）；`common/eshine_log_core.c` 以 EL2/RT 两套 CFLAGS 编译为 `elog_core_el2.o` 与 `elog_core_rt.o`。
- **测试与工具**：
  - `tools/verify/gate_suite.py`：fixture 门禁；`--suite smoke`（4 门：01, 02, 05, 06）、`--suite green`（72 门，含 8c4g 的 72–74）、`--suite heavy`（55, 56 两门）、`--suite all`（74 门）；`--gates <id>` 单门复现；`--strict-artifacts`；门定义在 `tools/verify/gatesuite/gates/*.py`。
  - `make host-test`（`tests/unit/` 宿主单测）；`scripts/bootstrap.sh`、`scripts/container.sh`、`scripts/build/setup-yocto.sh` 等构建/环境脚本；`meta-eshine/` Yocto 层；`3rd/` 第三方账本。

---

## 11. 走读检查点

1. **ABI 契约**：`vcpu.h` 的 `_Static_assert` 偏移、`preempt_save_frame` 对 `tpidr_el1` 的补存、`rtos/arch/arm64/vec.S` 的 272 字节帧布局——修改 `struct vcpu`、`struct rt_task` 或 vCPU 中断路径时必须同步检查汇编偏移。
2. **状态机默认拒绝**：`vm_life.c` 的 `allowed[][]` 与 `vm_transition()` 对非法迁移直接 panic；`stage2_window_toggle()` 对窗口状态做前置校验（只允许预期态翻转），失败返回 -1。
3. **调度与计费**：`sched.c` 的 FRT 预算按 `CNTPCT` 周期记账并跨帧边界归因；`vm_sched.c` 的 `run_admitted()` 是唤醒谓词、预算准入、中断注入与 vGIC 装载交织最密的地方，修改时重点关注 `wait_state` 转换与 `timer_owner`/`generation` 的发布顺序。
4. **系统寄存器陷阱放行面**：`exceptions.c` 对 `op0=2,op1=0,crn<=2` 与 `op0=3,op1=3,crn=9/14` 统一 RAZ/WI，覆盖调试与 PMU 寄存器；新增陷阱或扩展放行范围时需逐一核对读写方向。
5. **保持文档同步**：`hypervisor/AGENTS.md`、`rtos/AGENTS.md`、`tools/verify/AGENTS.md` 与 `LICENSING.md` 中的许可分层是本仓库的机器可读约束说明，修改能力边界或门禁编号时请同批更新。
