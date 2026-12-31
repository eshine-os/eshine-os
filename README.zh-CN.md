<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 Julian Chu -->

# eshine-os

从零实现的开源 ARM64 Type-1 Hypervisor（EL2）与 2-vCPU SMP RTOS。

在单一 ARM64 虚拟平台（QEMU `virt`）上同时运行自研 SMP RTOS、`PREEMPT_RT` 实时 Linux 6.6 与通用 Linux 6.6，通过 Stage-2 内存隔离与 SMMUv3/ITS 设备直通实现多域隔离。

[English](README.md) · [中文官网](https://www.eshine-os.org/zh/) · [Gitee 镜像](https://gitee.com/eshine-os/eshine-os) · [快速体验](#快速体验) · [源码导读](#源码导读)

[![CI](https://github.com/eshine-os/eshine-os/actions/workflows/ci.yml/badge.svg?branch=master)](https://github.com/eshine-os/eshine-os/actions/workflows/ci.yml)
[![Green suite and commit](https://www.eshine-os.org/ci/badge)](https://www.eshine-os.org/#verification)

- **三个隔离域**：默认 8 核 / 4 GiB QEMU 配置（`8c4g`）下，VM0 运行自研 2-vCPU SMP RTOS（BusyBox `ash` + 静态 musl ELF），VM1 运行 Linux `6.6-rt15`（`PREEMPT_RT`），VM2 运行通用 Linux 6.6，各占独立 CPU 与私有内存。
- **硬件辅助隔离与设备直通**：EL2 Stage-1 `W^X` 与多窗口 Stage-2 隔离/回收；可选 EL2 SMMUv3 + GICv3 ITS 双 Linux 并发 NVMe 直通，支持停机前排空在途读、PCI FLR 与离线 `ioswap` 换盘。
- **可复现验证**：74 项自动化 QEMU 门禁（72 项常规 CI + 2 项发布专项，严格零跳过、零波动），另附 SMMUv3/ITS 直通专项脚本。

> **当前边界：** 全部验证基于 QEMU `virt`。RK3588 已提供构建配置与启动包指南（[指南](docs/rk3588.md)、[构建与实板记录表](docs/rk3588-closeout.md)），实板启动与时延测量待完成。ASIL（ISO 26262）与 CAL（ISO/SAE 21434）均为设计目标，第三方认证尚未启动。

## NVMe 直通与离线换盘演示

[![两台 Linux 停止后交换 NVMe 控制器](https://www.eshine-os.org/assets/demo-nvme.v1.gif)](https://www.eshine-os.org/assets/demo-nvme.v1.mp4)

**[观看 24 秒回放](https://www.eshine-os.org/zh/#panel-nvme)** · [观看三域启动](https://www.eshine-os.org/zh/#panel-boot) · [观看双实时域](https://www.eshine-os.org/zh/#panel-rt)

VM2 持续读写的同时，EL2 在直接读请求未完成时停止 VM1，完成排空与 PCI FLR；待两台 Linux 均停止后，通过 `ioswap` 交换控制器归属，重建后双方分别读回对方磁盘上的原有数据。本回放基于 QEMU 11.2.0 与提交 `97d74b9` 的可选专项日志精简生成。

## 系统架构

![EL2 通过 Stage-2 隔离 VM0 RTOS、VM1 PREEMPT_RT 与 VM2 Linux](https://www.eshine-os.org/assets/architecture.zh.v8.svg)

默认 `8c4g` 配置分配 8 个物理 CPU 与 4 GiB 内存，CPU 6–7 空闲。

| 虚拟机 | 系统 | 物理 CPU | 私有内存 |
| --- | --- | --- | --- |
| VM0 | 自研 2-vCPU SMP RTOS | 0, 3 | 16 MiB |
| VM1 | Linux `6.6-rt15`（`PREEMPT_RT`） | 4, 5 | 1 GiB |
| VM2 | 通用 Linux 6.6 | 1, 2 | 1 GiB |

- **构建期资源生成**：[resources.py](scripts/build/resources.py) 统一生成平台/域头文件、链接脚本与启动参数，并校验各域 DTB（支持 `8c4g`、`4c`、`8c`、`12c8g`）。
- **EL2 Hypervisor**：全栈（EL2/EL1/EL0）仅支持 AArch64，整个架构不支持 AArch32（任意 AArch32 入口均按 fail-closed 拦截并隔离故障域）。Stage-1 `W^X` 与多窗口 Stage-2（32–39 bit 可变 IPA、VMID 0 保留、事务性回收），完整保存/恢复 EL1/EL0 上下文，控制台焦点与调度解耦，并提供 `cpustat` 计数。
- **VM0 SMP RTOS**：双 vCPU，默认启动 BusyBox `ash`（支持工作目录、常用 RAMFS 命令，删除或覆盖后已打开的文件仍可访问，目录改名后工作目录和目录 FD 仍指向原目录、重定向与管道），`rtctl`/`rttest` 特权请求需 **Ctrl+G** 人工确认，缺省 BusyBox 时回退至 `rescue>`；`rttest demo log [N]` 支持 1–64 次，默认 1 次。支持 [ELF Core Dump](rtos/diag/rt_crash.c) 与重启后保留 Panic 摘要。
- **双 Linux 域**：VM1 与 VM2 均使用 glibc + BusyBox 1.36.1 与独立可写内存根文件系统；VM2 另备 `virtio-blk` 持久存储及隔离的内外部 `virtio-net`。三域可运行[同一份静态 musl 程序](tools/ramfs/bin/hello)。

## 快速体验

Gitee 镜像与 GitHub `master` 保持同步，最新正式版为 [`v26.12`](https://github.com/eshine-os/eshine-os/releases/tag/v26.12)（[VERSION](VERSION)），国内建议直接从 Gitee 克隆：

```bash
# 国内推荐（Gitee 镜像）
git clone https://gitee.com/eshine-os/eshine-os.git
cd eshine-os

# 或从 GitHub 克隆
# git clone https://github.com/eshine-os/eshine-os.git && cd eshine-os
```

### 启动完整三域系统（默认 `8c4g`）

首次运行会下载并构建 Linux 6.6、Linux `6.6-rt15`、musl、BusyBox 与两份 initramfs（支持断点续传、镜像回退与 SHA-256 校验，见 [tools/artifacts.json](tools/artifacts.json)）。

**Docker（推荐）：**

```bash
scripts/container.sh build
scripts/container.sh run
```

也可先执行 `scripts/container.sh pull`，每次调用时沿用输出中的 `ESHINE_CONTAINER_ENGINE` 和 `ESHINE_CONTAINER_IMAGE` 赋值。示例中的 `run-lite` 启动 4 核轻量配置，启动三域请换成 `run`。Podman 用户设置 `ESHINE_CONTAINER_ENGINE=podman`。

发布版默认拉取对应的 `v<version>` 标签，开发版使用 `latest`。需要固定镜像时，将 `ESHINE_CONTAINER_IMAGE` 设为含 `@sha256:<digest>` 的镜像引用。`scripts/container.sh check` 按当前源码核对 GCC、Binutils、QEMU 版本、私有加载器和 Arm virt 机型。镜像内的 `/opt/toolchain/packages.tsv` 记录构建环境已安装的软件包。

**原生 Linux：**

```bash
make run
```

每个配置独占 `build/<board>/<profile>/`，其中包含资源目录 `resources/`、编译参数和 RTOS 镜像使用的 `ramfs.cpio`。I/O 专项使用 `io-test`、`io-wrap`、`io-linux` 替代配置名。单独执行 `make clean` 时传入与构建相同的板型、配置及 I/O 参数，仅清理选定目录，保留共享工具和根目录镜像。清理回绕配置用 `make ESHINE_IO_TEST=1 ESHINE_IO_WRAP=1 clean`，单独设置回绕开关会报错。EL2 和回绕专项日志默认保存到 `.work/logs/`。

需安装 Git、Make、Python 3、AArch64 GCC/binutils、`dtc`、`patch`、`xz-utils`、`libc6-dev-arm64-cross` 与 `qemu-system-aarch64`（依赖清单见 [docker/Dockerfile.build](docker/Dockerfile.build)，CI 使用 QEMU 10.2.1）。可通过 `ESHINE_DOWNLOAD_DIR`、`ESHINE_FETCH_MIRROR` 或 `ESHINE_PROXY` 指定缓存目录、镜像或代理。

#### 启动并验证三个域

进入 `hypervisor>` 后按顺序启动，等待上一域启动完成后再起下一域：

若物理核未上线，`vmrun` 会报告核编号，拒绝启动或恢复绑定该核的 VM。其他 VM 仍可运行。待该核上线后可重新执行 `vmrun`。

1. **VM0（SMP RTOS）**：依次输入 `vmcreate 0`、`vmrun 0`，待 `init: inittab processed` 后输入 `vmconsole 0`（如提示符被遮挡按回车），执行 `/bin/hello`。按 **Ctrl+]** 返回 EL2。
2. **VM1（`PREEMPT_RT` Linux）**：输入 `vmcreate 1`、`vmrun 1`，待 `Linux userland ready` 后输入 `vmconsole 1`，可验证 `uname -r`（`6.6.0-rt15`）、`cat /sys/kernel/realtime`（`1`）及 `/bin/hello`。按 **Ctrl+]** 返回 EL2。
3. **VM2（通用 Linux）**：输入 `vmcreate 2`、`vmrun 2`，待 `Linux userland ready` 后输入 `vmconsole 2`，运行 `/bin/hello`、`ps`、`free`。按 **Ctrl+]** 返回 EL2。
4. **查看状态与退出**：在 EL2 执行 `vmstat` 确认 `[0]`、`[1]`、`[2]` 均为 `VM_RUNNING`；按 **Ctrl+A** 后按 **x** 退出 QEMU。按 **Ctrl-^** 后按 **0/1/2/h** 可直切控制台。

<details>
<summary>保留项：无须下载 Linux 的 4 核轻量体验（run-lite）</summary>

仅需快速查看 EL2 与 VM0 时，可运行 4 核轻量夹具（VM1 为裸机程序，不下载 Linux）：

```bash
# Docker
scripts/container.sh run-lite

# 原生 Linux
make ESHINE_PROFILE=4c run-lite
```

首次启动出现 `Linux Image absent` 与 `initramfs absent` 属正常现象；未构建 BusyBox 时 VM0 会进入 `rescue>`，输入 `hello` 预期输出 `run: exited code=0`。

4 核冒烟检查先准备 musl 和 BusyBox，缓存未命中时准备步骤需要联网。第二步重新打包 VM0 RAMFS，Gate 06 必须看到 `ash>`。

```bash
ESHINE_CONTAINER_NETWORK=bridge scripts/container.sh make prepare-smoke
scripts/container.sh make verify-fast
```

也可用 `scripts/container.sh selftest` 构建工具链镜像并执行上述两步。原生 Linux 使用 `make prepare-smoke && make verify-fast`。

</details>

## 源码导读

- **EL2 启动与 Stage-1 页表权限**
  <br>[start.S](hypervisor/arch/arm64/start.S) → [el2_mmu.c](hypervisor/arch/arm64/mm/el2_mmu.c)
- **Stage-2 撤权与 Guest 故障异常**
  <br>[vm.c](hypervisor/kernel/vm/vm.c) → [stage2.c](hypervisor/arch/arm64/mm/stage2.c) → [exceptions.c](hypervisor/kernel/exceptions.c)
- **虚拟中断投递（vGICv3）**
  <br>[vgic.c](hypervisor/drivers/irqchip/vgic.c)
- **设备直通 DMA 与 MSI-X 路由（SMMUv3 / GICv3 ITS）**
  <br>[smmu.c](hypervisor/io/smmu.c) → [its.c](hypervisor/io/its.c) → [passthrough.c](hypervisor/io/passthrough.c)
- **VM0 RTOS 启动、调度与 EL0 地址空间隔离**
  <br>[rt_main.c](rtos/kernel/rt_main.c) → [rt_sched.c](rtos/kernel/rt_sched.c) → [rt_as.c](rtos/mm/rt_as.c)

完整中文走读见 [docs/code-walkthrough.md](docs/code-walkthrough.md)（*注：该文基于历史 4 核基线 `ce872e3` 撰写*）。

## 验证与当前边界

4c 测试配置的 VM1 运行裸机测试客体，可用 `help` 查看诊断命令。门禁 20 检查超长输入拒绝及 `el1fault` 记录异常后停机，门禁 66 检查优先级嵌套、中断内暂停恢复及 72 个 SPI 的交付和丢弃计数。块设备超时或完成记录异常时停用队列，重启客体后恢复。单扇区读取成功时应返回 512 字节数据和 1 字节状态。

VM0 用户 IPC 使用不透明句柄。子进程继承客户端连接和消息队列句柄。删除队列名称后，已打开的句柄仍可使用。队列优先级为 32 位无符号整数。通道名最长 47 字节，通道由创建进程管理，只有接收任务可以回复。设备服务通过文件描述符访问。详见 [IPC 授权矩阵](docs/rtos-ipc.md)。

VM0 的 CPU 亲和性在任务下次返回用户态时生效。原始系统调用 `exit`（93）只退出调用线程，组长也遵循这一规则。需要终止整个进程时，任意成员均可调用 `exit_group`（94）。详见[任务生命周期与门禁 26](docs/rtos-lifetime.md)。

VM0 在返回用户态时检查待递送信号，包括中断返回。SIGKILL 不可屏蔽。当前不支持作业控制，发送 SIGSTOP 返回 ENOSYS。详见[信号与异常处置](docs/rtos-signals.md)。

补充契约文档：[文件服务消息容量与栈](docs/rtos-service-abi.md)、[VM0 地址空间与 ASID 生命周期](docs/rtos-mmu.md)、[EL2 Stage-2 / 异常归属 / 资源隔离](docs/el2-isolation.md)。

| 入口 | 覆盖范围 | 说明 |
| --- | --- | --- |
| `make verify-fast` | 4 项冒烟检查 | 先执行 `make prepare-smoke` |
| `make verify-8c4g` | 门禁 72–74 | 需先运行 `scripts/bootstrap.sh --fetch`；覆盖 `8c4g` 完整用户态、双 Linux 启动隔离及双实时域负载验证 |
| `make verify` / `verify-heavy` / `verify-all` | 72 常规 / 2 发布专项 / 全部 74 项 | 与 GitHub Actions 三分片口径一致 |
| `scripts/container.sh make -f scripts/checks/qemu-io/minimal.mk` | 运行队列模型并构建回绕和双 Linux 的 EL2 镜像 | 不启动虚拟机 |
| `bash scripts/checks/qemu-io/wrap.sh` | 独立回绕专项，追加 64 轮 FLR，检查 402 条 SMMU 命令、67 条归属事件和 397 条 ITS 命令 | QEMU 11.2.0，原始 trace 和串口日志保存在 `${ESHINE_LOG_DIR}/io-wrap.*/` |
| `scripts/checks/qemu-io/{el2,linux,run}.sh` | 可选 NVMe 直通专项 | 位于 74 项门禁之外，依赖 QEMU 11.2.0（SMMUv3/ITS/NVMe/trace） |

56 号门禁需要本地工具链镜像。先运行 `scripts/container.sh build`，或用 `ESHINE_CONTAINER_IMAGE` 选择已有镜像。

双 Linux 专项在停机时按物理 SID 收集翻译故障。故障所属槽在退役时冻结，排空或 FLR 失败同样冻结。EL2 保留 RAM、页表、ITS 路由和设备，拒绝重建及换盘，健康域继续运行。共享队列状态不可信时请求关机。

运行 `make host-test` 可在宿主机验证 HAM 监督启动失败时的子进程回收和等待中断处理。参见[测试矩阵](tests/README.md)。

[可选三域实验](tests/README.md#three-domain-experiments)覆盖 8c4g 逐域重建和唤醒迟到采样，并提供 4c 长稳夹具，均独立于 CI。预检契约、超时上限与编译基线见[门禁证据与超时语义](docs/gate-evidence.md)。

更多配置项（`8c` / `8c1g` / `12c8g`、`dual_soak.py`、`ioswap` 细节、排障说明）请以英文版 [README.md](README.md) 为准。

- **实板状态**：目前仅完成 QEMU `virt` 验证；RK3588 与 Raspberry Pi 5 的实板启动与时延测量仍待进行。
- **认证边界**：ASIL / CAL 为设计目标，尚未启动第三方认证。
- **直通边界**：NVMe 专项依赖 QEMU 11.2.0 停机/复位语义，不覆盖热插拔、真实总线时序或掉电写入持久性。

## 参与贡献与许可

[置顶讨论 #8](https://github.com/eshine-os/eshine-os/discussions/8) · [入门任务](https://github.com/eshine-os/eshine-os/issues?q=is%3Aissue%20is%3Aopen%20label%3A%22good%20first%20issue%22) · [Issues](https://github.com/eshine-os/eshine-os/issues) · [贡献指南](CONTRIBUTING.md)

提交 PR 前请运行 `make prepare-smoke && make verify-fast` 并使用 `git commit -s` 签署 DCO。

主线采用分层许可：`hypervisor/`、`rtos/`、`linker.ld` 与 `tools/dtb/*` 为 `GPL-2.0-only`；共享 ABI（`common/`、`guest/include/*.h`, `guest/drivers/`）为 `GPL-2.0-only OR BSD-2-Clause`；`userland/`、工具、脚本与文档为 `BSD-2-Clause`。详见 [LICENSE](LICENSE)、[LICENSING.md](LICENSING.md)、[NOTICE](NOTICE) 与 [3rd/LEDGER.md](3rd/LEDGER.md)。历史 `v26.10` 与 `26.11-*` 标签中的原自研代码保留 Apache-2.0。

[第三方清单](3rd/LEDGER.md) 包含完整 musl 和裁剪后的 cJSON、zlib。运行 `python3 tools/sbom-check.py` 核对版本、归档、声明和许可证正文摘要。用 `scripts/bootstrap.sh --check` 检查构建记录和必需产物，用 `scripts/bootstrap.sh --fetch` 补齐缺失的库和头文件并刷新已变更的依赖。每次重建先校验摘要，再解压至新目录。完整 Linux 镜像在 `/etc/glibc-runtime` 记录实际加载器和共享库摘要。自定义交叉工具链时用 `GLIBC_COPYRIGHT` 指定对应 libc 包的版权文件。

[当前版本](VERSION) · [Releases](https://github.com/eshine-os/eshine-os/releases) · [GitHub](https://github.com/eshine-os/eshine-os) · [Gitee 镜像](https://gitee.com/eshine-os/eshine-os)

底层之光，守护生命 · The light beneath, guarding life.

4c 恢复镜像、可选开发根文件系统和门禁 55 的构建与验证见 [Yocto 层说明](meta-eshine/README.md)。
