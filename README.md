<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 Julian Chu -->

# eshine-os

**[Quick start](#quick-start) · [QEMU demos](#qemu-demos) · [Website](https://www.eshine-os.org/) · [中文官网](https://www.eshine-os.org/zh/) · [Blog](https://www.eshine-os.org/blog/) · [Contributing](CONTRIBUTING.md) · [Licensing](LICENSING.md)**

[![CI](https://github.com/eshine-os/eshine-os/actions/workflows/ci.yml/badge.svg)](https://github.com/eshine-os/eshine-os/actions/workflows/ci.yml)

eshine-os is an open-source ARM64 Type-1 hypervisor with its own 2-vCPU SMP RTOS. On QEMU `virt`, you can run the **same static musl ELF** in the RTOS (VM0) and upstream Linux 6.6 (VM2). In a separate isolation test, VM1 faults when it accesses a revoked shared page while VM0 keeps running.

> 底层之光，守护生命 · The light beneath, guarding life.

## Quick start

### 1. Boot QEMU without downloading Linux

Choose one path. Both start the EL2 console at `hypervisor>`. You start the guests from there.

**Docker** · Use an interactive terminal. The first command after cloning builds the toolchain image. Reuse it for subsequent runs. For Podman, export `ESHINE_CONTAINER_ENGINE=podman` in your shell.

```bash
git clone https://github.com/eshine-os/eshine-os.git && cd eshine-os
scripts/container.sh build && scripts/container.sh run-lite
```

**Native Linux** · Install Git, Make, Python 3, AArch64 cross GCC and binutils, `dtc` and `qemu-system-aarch64` (tested with QEMU 8.2.2). The [build image](docker/Dockerfile.build) lists Ubuntu packages for the full build.

```bash
git clone https://github.com/eshine-os/eshine-os.git && cd eshine-os
make run-lite
```

On a fresh checkout, `Linux Image absent` and `initramfs absent` are expected. They affect VM2 only.

### 2. Run the RTOS example

Enter each command at the indicated prompt. Press Enter after switching consoles if the prompt is hidden by boot messages.

| Prompt | Command | What to look for |
|---|---|---|
| `hypervisor>` | `vmcreate 0` | `vm0: CREATED` |
| `hypervisor>` | `vmrun 0` | Wait for `init: inittab processed` |
| `hypervisor>` | `vmconsole 0` | `rtos>` |
| `rtos>` | `run /bin/hello` | `musl: hello from /bin/hello` |

Press **Ctrl+]** to return to `hypervisor>`. Run `vmls` to see `[0] VM_RUNNING`. Press **Ctrl+A**, then **x** to exit QEMU.

### 3. Run the same binary on Linux

From the repository root, start a new session with **one** of the commands below. The first full run downloads sources and builds Linux 6.6, musl, BusyBox and the initramfs. Allow time for the build. Later runs reuse artifacts in `.work/`.

| Docker | Native Linux |
|---|---|
| `scripts/container.sh run` | `make run` |

Repeat step 2 through **Ctrl+]** and leave VM0 running. The [initramfs builder](scripts/build-initramfs.sh) copies the RTOS filesystem's [hello binary](tools/ramfs/bin/hello) into Linux.

| Prompt | Command | What to look for |
|---|---|---|
| `hypervisor>` | `vmcreate 2` | `vm2: CREATED` |
| `hypervisor>` | `vmrun 2` | Wait for `Run /init as init process` |
| `hypervisor>` | `vmconsole 2` | `~ #` |
| `~ #` | `/bin/hello` | `musl: hello from /bin/hello` |

Press **Ctrl+]**, then run `vmls`. Both `[0]` and `[2]` should show `VM_RUNNING`. Exit with **Ctrl+A**, then **x**.

### 4. Verify the build

Run the smoke suite from the repository root. It checks the host, EL2 MMU and VM0 boot without requiring Linux guest artifacts.

| Docker | Native Linux |
|---|---|
| `scripts/container.sh make verify-fast` | `make verify-fast` |

See [GitHub Actions](https://github.com/eshine-os/eshine-os/actions/workflows/ci.yml) for results by commit. The [gate suite](tools/verify/) separates the 54 regular checks from two heavy release checks. Use `python3 tools/verify/gate_suite.py --list` to inspect the current list.

## QEMU demos

### One ELF, two operating systems

![VM0 and VM2 run the same /bin/hello and both report VM_RUNNING](https://www.eshine-os.org/assets/demo-boot.v3.gif)

The RTOS shell uses `run /bin/hello`. The Linux shell runs `/bin/hello` directly. The [RTOS](tools/verify/gatesuite/gates/userland.py) and [Linux](tools/verify/gatesuite/gates/linux.py) checks exercise both paths.

### Revoke VM1 access and observe the fault

![VM1 faults on a revoked shared page while VM0 stays running in QEMU](https://www.eshine-os.org/assets/demo-security.v2.gif)

At EL2, `xvmacl 1 off` revokes VM1's shared mapping. The next `xvm` access in VM1 triggers a Stage-2 fault. Check `vmls` for `[1] VM_DEAD` and `[0] VM_RUNNING`. See [24.dual.stage2_acl](tools/verify/gatesuite/gates/dual.py) for the fault address and syndrome checks.

## System architecture

![EL2 isolates the VM0 RTOS, VM1 test guest and VM2 Linux on ARM64](https://www.eshine-os.org/assets/architecture.v5.png)

| Component | Role on QEMU `virt` |
|---|---|
| EL2 hypervisor | Runs directly on four virtual cores. Manages per-VM Stage-2 mappings, virtual GICv3, timers and virtio devices. |
| VM0 · RTOS | Schedules two vCPUs, isolates processes with Stage-1 page tables and provides IPC, a RAM filesystem and a shell. |
| VM1 · Test guest | Exercises fault isolation in the slot reserved for a future cockpit guest. |
| VM2 · Linux | Runs upstream Linux 6.6 with a BusyBox initramfs. A private virtio-net link supports UDP exchanges with VM0. |

**Memory protection.** EL2 and the RTOS separate executable code from writable data (`W^X`). [19.rtos.uaccess_wx](tools/verify/gatesuite/gates/rtos.py) checks the faults raised when EL0 writes to executable code or executes writable data.

**Hardware and certification.** The [board abstraction](hypervisor/platform/) includes an RK3588 build configuration. Hardware bring-up and on-board timing measurements remain open. ASIL (ISO 26262) and CAL (ISO/SAE 21434) levels are design targets. Formal third-party certification has not started.

## 5-minute code reading map

| Follow the execution path | Start here |
|---|---|
| Boot EL2 and set page permissions | [start.S](hypervisor/arch/arm64/start.S) → [el2_mmu.c](hypervisor/arch/arm64/mm/el2_mmu.c) |
| Trace a revoked mapping to a guest fault | [vm.c](hypervisor/kernel/vm.c) → [stage2.c](hypervisor/arch/arm64/mm/stage2.c) → [exceptions.c](hypervisor/kernel/exceptions.c) |
| Follow a virtual interrupt | [vgic.c](hypervisor/drivers/vgic.c) |
| Start VM0, schedule tasks and isolate processes | [rt_main.c](rtos/rt_main.c) → [rt_sched.c](rtos/rt_sched.c) → [rt_as.c](rtos/rt_as.c) |

## Contributing and licensing

Julian Chu started eshine-os. The project uses cross-model code review and replayable QEMU tests. Join [Discussions](https://github.com/eshine-os/eshine-os/discussions) or [report an issue](https://github.com/eshine-os/eshine-os/issues) in English or Chinese. For a pull request, run `make verify-fast` and follow the [DCO sign-off instructions](CONTRIBUTING.md).

The hypervisor and RTOS use `GPL-2.0-only`. The shared ABI (`common/` and `guest/*.h`) uses `GPL-2.0-only OR BSD-2-Clause`. Project tools, scripts and examples use `BSD-2-Clause`. See [LICENSE](LICENSE), [LICENSING.md](LICENSING.md), [NOTICE](NOTICE) and the [third-party ledger](3rd/LEDGER.md).

[Mainline version](VERSION) · [Releases](https://github.com/eshine-os/eshine-os/releases) · [Gitee](https://gitee.com/eshine-os/eshine-os). Original project code in `v26.10` and `26.11-*` retains its Apache-2.0 license.
