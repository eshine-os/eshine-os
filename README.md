<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 Julian Chu -->

# eshine-os

**[Quick start](#quick-start) · [Same ELF](#qemu-demos) · [Stage-2 isolation](#revoke-vm1-access-and-observe-the-fault) · [Architecture](#system-architecture) · [中文快速体验](https://www.eshine-os.org/zh/#quickstart) · [Community](#contributing-and-licensing)**

[![CI](https://github.com/eshine-os/eshine-os/actions/workflows/ci.yml/badge.svg?branch=master)](https://github.com/eshine-os/eshine-os/actions/workflows/ci.yml)
[![Green suite and commit](https://www.eshine-os.org/ci/badge)](https://www.eshine-os.org/#verification)

eshine-os is an ARM64 Type-1 hypervisor and a 2-vCPU SMP RTOS. On QEMU `virt`, the RTOS runs alongside upstream Linux 6.6. EL2 isolates guest memory with Stage-2 page tables.

> 底层之光，守护生命 · The light beneath, guarding life.

<a id="qemu-demos"></a>
## One ELF on RTOS and Linux

VM0 and VM2 run the [same static musl executable](tools/ramfs/bin/hello). Both greetings start with `musl: hello from /bin/hello`. See the [RTOS](tools/verify/gatesuite/gates/userland.py) and [Linux](tools/verify/gatesuite/gates/linux.py) checks. [Replay the serial log excerpts](https://www.eshine-os.org/#demos) from QEMU 10.2.1.

![VM0 and VM2 run the same /bin/hello and both report VM_RUNNING](https://www.eshine-os.org/assets/demo-boot.v5.gif)

## Quick start

### 1. Boot without downloading Linux

Use [master](https://github.com/eshine-os/eshine-os/tree/master) · [27.04-dev](VERSION). Clone once. Choose Docker or native Linux, then run the first command in that column.

```bash
git clone https://github.com/eshine-os/eshine-os.git && cd eshine-os
```

- **Docker** — Run `scripts/container.sh build` once in an interactive terminal. For Podman, export `ESHINE_CONTAINER_ENGINE=podman` first.
- **Native Linux** — Install Git, Make, Python 3, AArch64 GCC and binutils, `dtc` and `qemu-system-aarch64`. CI uses QEMU 10.2.1. Smoke tests also pass on 8.2.2. See the [build image](docker/Dockerfile.build) for Ubuntu packages.

| Task | Docker | Native Linux |
|---|---|---|
| Boot to `hypervisor>` | `scripts/container.sh run-lite` | `make run-lite` |
| Smoke tests | `scripts/container.sh make verify-fast` | `make verify-fast` |
| Boot with Linux (optional) | `scripts/container.sh run` | `make run` |

### 2. Run the RTOS example

| Prompt | Command | What to look for |
|---|---|---|
| `hypervisor>` | `vmcreate 0` | `vm0: CREATED` |
| `hypervisor>` | `vmrun 0` | Wait for `init: inittab processed` |
| `hypervisor>` | `vmconsole 0` | `rtos>` |
| `rtos>` | `run /bin/hello` | `run: exited code=0` |

Boot also prints the greeting. Check the exit code after your command. Press **Ctrl+]** to return to EL2 and run `vmstat`. Look for `[0] VM_RUNNING`.

<details><summary>Console shortcuts and interactive shell</summary>

- At `hypervisor>`, run `vmstat 0` for CPU bindings, budget and exit counters.
- At `rtos>`, enter `bsh` for an interactive BusyBox `ash` shell. It runs `/bin/hello` directly via `execve`.
- Both consoles support `help` and `help keys` for history, Tab completion, cursor movement and the **Ctrl+C** safe-point interrupt.
- Press **Ctrl-^**, then **0**, **1**, **2** or **h** to switch consoles.

</details>

For the [isolation test](#revoke-vm1-access-and-observe-the-fault), leave VM0 running. To exit QEMU, press **Ctrl+A**, then **x**.

### 3. Check your setup

Run the smoke tests from step 1 in the repository root. Expect **4/4 passing** for the host, EL2 MMU and VM0 boot. No Linux guest image is required.

<details><summary>Troubleshooting boot and smoke tests</summary>

- If <code>run-lite</code> or <code>scripts/container.sh</code> is missing, check your branch. These examples use master. The first release, v26.10, predates both.
- <code>Linux Image absent</code> and <code>initramfs absent</code> are expected on a fresh lightweight boot. Only VM2 needs these files.
- If boot output covers a prompt, press Enter. Wait for <code>init: inittab processed</code> before switching to VM0.
- If Ubuntu QEMU cannot find <code>efi-virtio.rom</code>, install <code>ipxe-qemu</code>.
- If a long checkout path causes <code>AF_UNIX path too long</code>, run <code>ESHINE_RUN_DIR=.work/run make verify-fast</code> from the repository root on native Linux.

</details>

### 4. Optional — run the same binary on Linux

Start a new session with **Boot with Linux** from step 1. The first run downloads sources and builds Linux 6.6, musl, BusyBox and the initramfs. Later runs reuse `.work/`.

Repeat step 2 through **Ctrl+]** and leave VM0 running. The [initramfs builder](scripts/build-initramfs.sh) copies the RTOS filesystem's [hello binary](tools/ramfs/bin/hello) into Linux.

| Prompt | Command | What to look for |
|---|---|---|
| `hypervisor>` | `vmcreate 2` | `vm2: CREATED` |
| `hypervisor>` | `vmrun 2` | Wait for `Run /init as init process` |
| `hypervisor>` | `vmconsole 2` | `~ #` |
| `~ #` | `/bin/hello` | `musl: hello from /bin/hello` |

Press **Ctrl+]**, then run `vmstat`. Both `[0]` and `[2]` should show `VM_RUNNING`. Exit with **Ctrl+A**, then **x**.

<a id="revoke-vm1-access-and-observe-the-fault"></a>
## Stage-2 fault isolation

![VM1 faults on a revoked shared page while VM0 stays running in QEMU](https://www.eshine-os.org/assets/demo-security.v4.gif)

1. Leave VM0 running after step 2. At `hypervisor>`, enter `vmcreate 1`, then `vmrun 1`. Wait for `[vm1] uart irq on`.
2. Enter `vmconsole 1`. Press Enter if the prompt is hidden. At `vm1>`, run `xvm` and wait for `xvm: acked`. Enter `host` to return to EL2.
3. Run `xvmacl 1 off`. After `xvm: window revoked`, enter `vmconsole 1` and run `xvm` again.
4. The access triggers a Stage-2 fault. Press Enter and run `vmstat` at EL2. Look for `[0] VM_RUNNING` and `[1] VM_DEAD`.

[Gate 24](tools/verify/gatesuite/gates/dual.py) checks the fault address and syndrome. [Gate 60](tools/verify/gatesuite/gates/fault_recover.py) separately checks that both guests run after EL2 recreates VM1 on watchdog timeout.

After the lightweight build, run `python3 tools/verify/gate_suite.py --gates 24,60 --strict-artifacts` from the repository root. Expect **2/2 passing**.

## System architecture

ASIL (ISO 26262) and CAL (ISO/SAE 21434) levels are design targets. Formal third-party certification has not started.

![EL2 isolates the VM0 RTOS, VM1 test guest and VM2 Linux on ARM64](https://www.eshine-os.org/assets/architecture.v6.svg)

| Component | Role on QEMU `virt` |
|---|---|
| EL2 hypervisor | Enforces per-VM CPU budgets and Stage-2 mappings on four cores. Virtualizes GICv3 interrupts and per-vCPU timers. |
| VM0 · RTOS | Runs on two vCPUs with Stage-1 process isolation, high-resolution timers, priority inheritance for futexes and queued real-time signals. |
| VM1 · Test guest | Exercises fault isolation in the slot reserved for a future cockpit guest. |
| VM2 · Linux | Runs upstream Linux 6.6 with a BusyBox initramfs. Supports a persistent virtio-blk partition and separate virtio-net interfaces for private UDP traffic with VM0 and external traffic. |

VM0 records thread state in an [ELF core dump](rtos/rt_crash.c) and can retain a panic summary across restarts.

## Verification

See [GitHub Actions](https://github.com/eshine-os/eshine-os/actions/workflows/ci.yml) for results by commit. The [gate suite](tools/verify/) separates the 69 regular checks from two heavy release checks. Use `python3 tools/verify/gate_suite.py --list` to inspect the current list.

- [Gate 19](tools/verify/gatesuite/gates/rtos.py) tests `W^X` in the RTOS. EL0 cannot write executable pages or execute writable pages. EL2 also enforces `W^X`.
- [Gate 63](tools/verify/gatesuite/gates/ham_policy.py) checks that VM0 restarts a failing service once and stops after the second failure.
- [Gate 64](tools/verify/gatesuite/gates/vm2_io.py) checks that VM2 reads back disk data after a cold boot.
- Gate 65 checks for private network traffic during an external gateway ping. On 2026-12-19, Linux on QEMU 8.2.2 reported a paging fault during SMP startup before the ping ran.

**Hardware.** The [RK3588 bring-up guide](docs/rk3588.md) covers the board build, boot bundle and loader requirements. On-board boot and latency measurements remain open.

## 5-minute code reading map

| Follow the execution path | Start here |
|---|---|
| Boot EL2 and set page permissions | [start.S](hypervisor/arch/arm64/start.S) → [el2_mmu.c](hypervisor/arch/arm64/mm/el2_mmu.c) |
| Trace a revoked mapping to a guest fault | [vm.c](hypervisor/kernel/vm.c) → [stage2.c](hypervisor/arch/arm64/mm/stage2.c) → [exceptions.c](hypervisor/kernel/exceptions.c) |
| Follow a virtual interrupt | [vgic.c](hypervisor/drivers/vgic.c) |
| Start VM0, schedule tasks and isolate processes | [rt_main.c](rtos/rt_main.c) → [rt_sched.c](rtos/rt_sched.c) → [rt_as.c](rtos/rt_as.c) |

[Walk through the code](docs/code-walkthrough.md) from the first EL2 instruction to `run /bin/hello`.

## Contributing and licensing

Julian Chu started eshine-os. The project uses cross-model code review and replayable QEMU tests. Join [Discussion #8](https://github.com/eshine-os/eshine-os/discussions/8), find a [first issue](https://github.com/eshine-os/eshine-os/issues?q=is%3Aissue%20is%3Aopen%20label%3A%22good%20first%20issue%22) or [report a bug](https://github.com/eshine-os/eshine-os/issues) in English or Chinese. Before opening a pull request, run `make verify-fast` and [sign off your commits](CONTRIBUTING.md).

The hypervisor and RTOS use `GPL-2.0-only`. The shared ABI (`common/` and `guest/*.h`) uses `GPL-2.0-only OR BSD-2-Clause`. Project tools, scripts and examples use `BSD-2-Clause`. See [LICENSE](LICENSE), [LICENSING.md](LICENSING.md), [NOTICE](NOTICE) and the [third-party ledger](3rd/LEDGER.md).

[Mainline version](VERSION) · [Releases](https://github.com/eshine-os/eshine-os/releases) · [Gitee](https://gitee.com/eshine-os/eshine-os). Original project code in `v26.10` and `26.11-*` retains its Apache-2.0 license.
