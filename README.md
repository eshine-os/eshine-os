<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 Julian Chu -->

# eshine-os

**[Quick start](#quick-start) · [Demos](#qemu-demos) · [Architecture](#system-architecture) · [中文快速体验](https://www.eshine-os.org/zh/#quickstart) · [Community](#contributing-and-licensing)**

[![CI](https://github.com/eshine-os/eshine-os/actions/workflows/ci.yml/badge.svg?branch=master)](https://github.com/eshine-os/eshine-os/actions/workflows/ci.yml)
[![Green suite and commit](https://www.eshine-os.org/ci/badge)](https://www.eshine-os.org/#verification)

eshine-os is an open-source ARM64 Type-1 hypervisor with its own 2-vCPU SMP RTOS. On QEMU `virt`, you can run the **same static musl ELF** in the RTOS (VM0) and upstream Linux 6.6 (VM2). In a separate isolation test, VM1 faults when it accesses a revoked shared page while VM0 keeps running.

> 底层之光，守护生命 · The light beneath, guarding life.

## QEMU demos

[One ELF, two operating systems](https://www.eshine-os.org/#panel-boot) · [Fault isolation](#revoke-vm1-access-and-observe-the-fault)

![VM0 and VM2 run the same /bin/hello and both report VM_RUNNING](https://www.eshine-os.org/assets/demo-boot.v5.gif)

Both demos show selected lines from QEMU 10.2.1 serial logs. Enter `run /bin/hello` in the RTOS and `/bin/hello` in Linux. Both print `musl: hello from /bin/hello`. The [RTOS](tools/verify/gatesuite/gates/userland.py) and [Linux](tools/verify/gatesuite/gates/linux.py) checks exercise both paths.

## Quick start

### 1. Boot QEMU without downloading Linux

**Start from [master](https://github.com/eshine-os/eshine-os/tree/master) · [27.04-dev](VERSION).**

Choose one path. Both start the EL2 console at `hypervisor>`. You start the guests from there.

**Docker** · Use an interactive terminal. The first command after cloning builds the toolchain image. Reuse it for subsequent runs. For Podman, export `ESHINE_CONTAINER_ENGINE=podman` in your shell.

```bash
git clone https://github.com/eshine-os/eshine-os.git && cd eshine-os
scripts/container.sh build && scripts/container.sh run-lite
```

**Native Linux** · Install Git, Make, Python 3, AArch64 cross GCC and binutils, `dtc` and `qemu-system-aarch64` (QEMU 10.2.1 is the CI baseline, 8.2.2 also passes smoke tests). The [build image](docker/Dockerfile.build) lists Ubuntu packages for the full build.

```bash
git clone https://github.com/eshine-os/eshine-os.git && cd eshine-os
make run-lite
```

### 2. Run the RTOS example

Enter each command at the indicated prompt. Press Enter after switching consoles if the prompt is hidden by boot messages.

| Prompt | Command | What to look for |
|---|---|---|
| `hypervisor>` | `vmcreate 0` | `vm0: CREATED` |
| `hypervisor>` | `vmrun 0` | Wait for `init: inittab processed` |
| `hypervisor>` | `vmconsole 0` | `rtos>` |
| `rtos>` | `run /bin/hello` | `run: exited code=0` |

Boot also prints the greeting. Check the exit code immediately after **your** command.

Press **Ctrl+]** to return to `hypervisor>`. Run `vmstat` to see `[0] VM_RUNNING`. Run `vmstat 0` for CPU bindings, budget and exit counters. At `rtos>`, enter `bsh` for an interactive BusyBox `ash` session (which runs `/bin/hello` directly via `execve`). Both `hypervisor>` and `rtos>` support `help`, `help keys` (history, Tab completion, inline cursor editing, and `Ctrl+C` safe-point interrupt), and `Ctrl-^` then `0`/`1`/`2`/`h` to switch consoles. Press **Ctrl+A**, then **x** to exit QEMU.

### 3. Check your setup

Run the smoke suite from the repository root. It checks the host, EL2 MMU and VM0 boot without requiring Linux guest artifacts.

| Docker | Native Linux |
|---|---|
| `scripts/container.sh make verify-fast` | `make verify-fast` |

Expect **4/4 passing**.

<details>
<summary>Troubleshooting boot and smoke tests</summary>

- If <code>run-lite</code> or <code>scripts/container.sh</code> is missing, check your branch. These examples use master. The first release, v26.10, predates both.
- <code>Linux Image absent</code> and <code>initramfs absent</code> are expected on a fresh lightweight boot. Only VM2 needs these files.
- If boot output covers the prompt, press Enter. Wait for <code>init: inittab processed</code> before switching to VM0.
- If Ubuntu QEMU cannot find <code>efi-virtio.rom</code>, install <code>ipxe-qemu</code>.
- If a long checkout path causes <code>AF_UNIX path too long</code>, run <code>ESHINE_RUN_DIR=.work/run make verify-fast</code> from the repository root on native Linux.

</details>

See [GitHub Actions](https://github.com/eshine-os/eshine-os/actions/workflows/ci.yml) for results by commit. The [gate suite](tools/verify/) separates the 69 regular checks from two heavy release checks. Use `python3 tools/verify/gate_suite.py --list` to inspect the current list.

### 4. Optional — run the same binary on Linux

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

Press **Ctrl+]**, then run `vmstat`. Both `[0]` and `[2]` should show `VM_RUNNING`. Exit with **Ctrl+A**, then **x**.

## Revoke VM1 access and observe the fault

![VM1 faults on a revoked shared page while VM0 stays running in QEMU](https://www.eshine-os.org/assets/demo-security.v4.gif)

After VM1 acknowledges the first `xvm` exchange, enter `host` to return to EL2 and run `xvmacl 1 off`. Run `vmconsole 1` and enter `xvm` again. The access to the revoked page triggers a Stage-2 fault. Check `vmstat` for `[1] VM_DEAD` and `[0] VM_RUNNING`. See [24.dual.stage2_acl](tools/verify/gatesuite/gates/dual.py) for the fault address and syndrome checks.

**Watchdog recovery.** [Gate 60](tools/verify/gatesuite/gates/fault_recover.py) arms VM1's watchdog, waits for EL2 to recreate VM1, then checks that both VM0 and VM1 report `VM_RUNNING`.

After the lightweight build, run both tests from the repository root. Expect **2/2 passing**.

```bash
python3 tools/verify/gate_suite.py --gates 24,60 --strict-artifacts
```

## System architecture

ASIL (ISO 26262) and CAL (ISO/SAE 21434) levels are design targets. Formal third-party certification has not started.

![EL2 isolates the VM0 RTOS, VM1 test guest and VM2 Linux on ARM64](https://www.eshine-os.org/assets/architecture.v5.png)

| Component | Role on QEMU `virt` |
|---|---|
| EL2 hypervisor | Enforces per-VM CPU budgets and Stage-2 mappings on four cores. Virtualizes GICv3 interrupts and per-vCPU timers. |
| VM0 · RTOS | Runs on two vCPUs with Stage-1 process isolation, high-resolution timers, priority inheritance for futexes and queued real-time signals. |
| VM1 · Test guest | Exercises fault isolation in the slot reserved for a future cockpit guest. |
| VM2 · Linux | Runs upstream Linux 6.6 with a BusyBox initramfs. Supports a persistent virtio-blk partition and separate virtio-net interfaces for private UDP traffic with VM0 and external traffic. |

**Memory protection.** EL2 and the RTOS separate executable code from writable data (`W^X`). [19.rtos.uaccess_wx](tools/verify/gatesuite/gates/rtos.py) checks the faults raised when EL0 writes to executable code or executes writable data.

**RTOS diagnostics.** VM0 can capture thread state in an [ELF core dump](rtos/rt_crash.c) and retain a kernel panic summary across a guest restart.

**Service recovery.** VM0 can limit how often a failing service restarts. [Gate 63](tools/verify/gatesuite/gates/ham_policy.py) forces the probe service to fail twice. The supervisor restarts it once, then stops retrying.

**Linux I/O.** [Gate 64](tools/verify/gatesuite/gates/vm2_io.py) writes to a virtual disk and reads the data back after a cold boot. Gate 65 checks whether the private interface stays idle during an external gateway ping. In a 2026-12-19 run of gate 65 on QEMU 8.2.2, Linux reported a paging fault during SMP startup, before the ping ran.

**Hardware.** The [RK3588 bring-up guide](docs/rk3588.md) covers the board build, boot bundle and loader requirements. On-board boot and latency measurements remain open.

## 5-minute code reading map

| Follow the execution path | Start here |
|---|---|
| Boot EL2 and set page permissions | [start.S](hypervisor/arch/arm64/start.S) → [el2_mmu.c](hypervisor/arch/arm64/mm/el2_mmu.c) |
| Trace a revoked mapping to a guest fault | [vm.c](hypervisor/kernel/vm.c) → [stage2.c](hypervisor/arch/arm64/mm/stage2.c) → [exceptions.c](hypervisor/kernel/exceptions.c) |
| Follow a virtual interrupt | [vgic.c](hypervisor/drivers/vgic.c) |
| Start VM0, schedule tasks and isolate processes | [rt_main.c](rtos/rt_main.c) → [rt_sched.c](rtos/rt_sched.c) → [rt_as.c](rtos/rt_as.c) |

For a full step-by-step walkthrough from the first EL2 instruction to `run /bin/hello`, including commands, observed output and review checkpoints, see [docs/code-walkthrough.md](docs/code-walkthrough.md).

## Contributing and licensing

Julian Chu started eshine-os. The project uses cross-model code review and replayable QEMU tests. Start with [Discussion #8](https://github.com/eshine-os/eshine-os/discussions/8), browse [open good first issues](https://github.com/eshine-os/eshine-os/issues?q=is%3Aissue%20is%3Aopen%20label%3A%22good%20first%20issue%22) or [report an issue](https://github.com/eshine-os/eshine-os/issues) in English or Chinese. For a pull request, run `make verify-fast` and follow the [DCO sign-off instructions](CONTRIBUTING.md).

The hypervisor and RTOS use `GPL-2.0-only`. The shared ABI (`common/` and `guest/*.h`) uses `GPL-2.0-only OR BSD-2-Clause`. Project tools, scripts and examples use `BSD-2-Clause`. See [LICENSE](LICENSE), [LICENSING.md](LICENSING.md), [NOTICE](NOTICE) and the [third-party ledger](3rd/LEDGER.md).

[Mainline version](VERSION) · [Releases](https://github.com/eshine-os/eshine-os/releases) · [Gitee](https://gitee.com/eshine-os/eshine-os). Original project code in `v26.10` and `26.11-*` retains its Apache-2.0 license.
