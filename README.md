<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 Julian Chu -->

# eshine-os

An open-source ARM64 Type-1 hypervisor (EL2) and 2-vCPU SMP RTOS built from scratch.

Run a custom SMP RTOS, `PREEMPT_RT` Linux 6.6, and standard Linux 6.6 side by side on QEMU `virt`, with hardware-assisted Stage-2 memory isolation and SMMUv3/ITS device passthrough.

[Quick start](#quick-start) · [Architecture](#system-architecture) · [Explore the code](#5-minute-code-reading-map) · [Verification](#verification) · [中文 README](README.zh-CN.md) · [Website](https://www.eshine-os.org/)

[![CI](https://github.com/eshine-os/eshine-os/actions/workflows/ci.yml/badge.svg?branch=master)](https://github.com/eshine-os/eshine-os/actions/workflows/ci.yml)
[![Green suite and commit](https://www.eshine-os.org/ci/badge)](https://www.eshine-os.org/#verification)

- **Three isolated guests** — Default 8-core / 4 GiB QEMU layout (`8c4g`): VM0 runs a custom 2-vCPU SMP RTOS (BusyBox `ash` + static musl ELF), VM1 runs Linux `6.6-rt15` (`PREEMPT_RT`), and VM2 runs standard Linux 6.6, each with dedicated CPUs and private RAM.
- **Hardware-assisted memory & device isolation** — EL2 Stage-1 `W^X` and multi-window Stage-2 isolation/reclamation, plus optional EL2 SMMUv3 + GICv3 ITS concurrent dual-Linux NVMe passthrough with in-flight read draining, PCI FLR, and offline `ioswap`.
- **Reproducible verification** — 74 automated QEMU checks (72 regular CI gates + 2 heavy release gates, strict zero-skip/zero-flaky), plus dedicated SMMUv3/ITS I/O passthrough scripts.

> **Current scope:** Verified on QEMU `virt`. An RK3588 build and boot bundle are available ([guide](docs/rk3588.md), [build and bench record](docs/rk3588-closeout.md)); on-board boot and latency validation remain pending. ASIL (ISO 26262) and CAL (ISO/SAE 21434) levels are design targets — formal third-party certification has not started.

## QEMU NVMe passthrough demo

[![Two Linux guests exchange NVMe controllers after both stop](https://www.eshine-os.org/assets/demo-nvme.v1.gif)](https://www.eshine-os.org/assets/demo-nvme.v1.mp4)

**[Watch the 24-second replay](https://www.eshine-os.org/#panel-nvme)** · [Watch all three guests boot](https://www.eshine-os.org/#panel-boot) · [Run the NVMe test](#nvme-passthrough)

VM2 continues I/O while EL2 stops VM1 with a direct read in flight, drains the controller, and runs PCI function-level reset (FLR). Once both Linux guests stop, `ioswap` exchanges their NVMe controllers so each guest reads the other disk’s data. This edited serial replay comes from the optional `8c4g` test on QEMU 11.2.0 at `97d74b9`.

## System architecture

![EL2 isolates the VM0 RTOS, VM1 PREEMPT_RT and VM2 Linux on ARM64](https://www.eshine-os.org/assets/architecture.v8.svg)

The default `8c4g` profile allocates eight physical CPUs and 4 GiB of RAM. CPUs 6 and 7 remain idle.

| Guest | System | Physical CPUs | Private RAM |
| --- | --- | --- | --- |
| VM0 | Custom 2-vCPU SMP RTOS | 0, 3 | 16 MiB |
| VM1 | Linux `6.6-rt15` (`PREEMPT_RT`) | 4, 5 | 1 GiB |
| VM2 | Standard Linux 6.6 | 1, 2 | 1 GiB |

[Watch all three guests boot](https://www.eshine-os.org/#panel-boot) · [Watch both real-time domains under load](https://www.eshine-os.org/#panel-rt) · [Architecture and timing page](https://www.eshine-os.org/dual-rt/)

- **Build-time resource generation:** [resources.py](scripts/build/resources.py) generates platform/domain headers, linker layout, and QEMU/RK3588 launch arguments while validating each guest DTB across `8c4g` (default), `4c` (test fixture), `8c`, and `12c8g` profiles.
- **EL2 hypervisor & isolation:** Strictly AArch64-only across EL2, EL1, and EL0 (AArch32 is unsupported architecture-wide; any AArch32 entry traps fail-closed to guest fault isolation). Stage-1 MMU enforces `W^X` from a bounded pool using hardware `PARange` for `TCR_EL2.PS`. Guest Stage-2 supports multi-window memory and passthrough devices, variable 32–39 bit IPA (`VTCR_EL2`), VMID 0 reservation, full EL1/EL0 context preservation, decoupled console focus, transactional teardown reclamation, and `cpustat` counters.
- **VM0 SMP RTOS:** Runs on two vCPUs with BusyBox `ash` as its default shell (per-process working directories, RAMFS commands with open files retained after unlink or replacement and directory references preserved across rename, redirection, pipes), operator-confirmed `rtctl`/`rttest` admin requests (**Ctrl+G**), a minimal `rescue>` fallback when BusyBox is absent, [ELF core dumps](rtos/diag/rt_crash.c), and panic summaries retained across restarts.
- **Dual Linux domains:** Both VM1 (`6.6-rt15`) and VM2 (`6.6`) run glibc-based BusyBox 1.36.1 (`init`, `syslogd`, serial root shell) on private writable volatile RAM roots. VM2 uses `virtio-blk` for optional persistent storage and separate `virtio-net` interfaces for private VM0 traffic and external networking. All three guests execute the [same static musl binary](tools/ramfs/bin/hello).

## Quick start

Clone the [master branch](https://github.com/eshine-os/eshine-os/tree/master) ([27.04-dev](VERSION)) or the [`v26.12` release](https://github.com/eshine-os/eshine-os/releases/tag/v26.12):

```bash
git clone https://github.com/eshine-os/eshine-os.git
cd eshine-os
```

### Boot all three guests (default `8c4g`)

The default command builds and boots VM0 (SMP RTOS), VM1 (`PREEMPT_RT` Linux 6.6), and VM2 (standard Linux 6.6). On the first run, it downloads and builds Linux 6.6, Linux `6.6-rt15`, musl, BusyBox, and both initramfs images.

**Docker** (recommended for reproducible toolchain):

```bash
scripts/container.sh build
scripts/container.sh run
```

To use the prebuilt toolchain image instead, run `scripts/container.sh pull` inside the checkout and use the printed `ESHINE_CONTAINER_ENGINE` and `ESHINE_CONTAINER_IMAGE` assignments for each command. The example uses `run-lite` for the 4c guest. Replace `run-lite` with `run` for all three domains. For Podman, export `ESHINE_CONTAINER_ENGINE=podman`.

Release checkouts select the matching `v<version>` tag. Development checkouts use `latest`. Set `ESHINE_CONTAINER_IMAGE` to an image reference with `@sha256:<digest>` to select an exact build. `scripts/container.sh check` verifies GCC, Binutils, QEMU versions, the private loader and the Arm virt machine against the checkout. The image records installed build packages in `/opt/toolchain/packages.tsv`.

**Native Linux**:

```bash
make run
```

Requires Git, Make, Python 3, AArch64 GCC/binutils, `dtc`, `patch`, `xz-utils`, `libc6-dev-arm64-cross`, and `qemu-system-aarch64` (see [docker/Dockerfile.build](docker/Dockerfile.build); CI uses QEMU 10.2.1). Source downloads display progress, resume `.part` files, fall back across pinned mirrors in [tools/artifacts.json](tools/artifacts.json), and verify SHA-256 checksums. Override with `ESHINE_DOWNLOAD_DIR`, `ESHINE_FETCH_MIRROR`, or `https_proxy` / `ESHINE_PROXY`. After the first build, use `make run-lite` to reuse existing images.

#### Interact with all three guests

At the `hypervisor>` prompt, create and start each domain in order, waiting for each guest to finish booting:

If a host CPU fails to come online, `vmrun` reports its number and refuses to start or resume VMs pinned to it. Other VMs remain available. Retry after the CPU comes online.

1. **VM0 (SMP RTOS):** Enter `vmcreate 0`, then `vmrun 0`. Wait for `init: inittab processed`, enter `vmconsole 0` (press Enter if needed), and run `/bin/hello` inside `ash>` (plus `cd`, `pwd`, `ls`, `mkdir`, `rm`, `cp`, `mv`, `touch`, `stat`, `sync`, redirection, and pipes). Press **Ctrl+]** to return to EL2.
2. **VM1 (`PREEMPT_RT` Linux):** Enter `vmcreate 1`, then `vmrun 1`. Wait for `Linux userland ready`, enter `vmconsole 1`, then check:
   - `uname -r` (expect `6.6.0-rt15`)
   - `cat /sys/kernel/realtime` (expect `1`)
   - `chrt -f 50 sh -c 'chrt -p $$'` (FIFO scheduling)
   - `/bin/hello`
   Press **Ctrl+]** to return to EL2.
3. **VM2 (standard Linux):** Enter `vmcreate 2`, then `vmrun 2`. Wait for `Linux userland ready`, enter `vmconsole 2`, and run `/bin/hello`, `ps`, `free`, or `busybox --list`. Press **Ctrl+]** to return to EL2.
4. **Verify status & exit:** Run `vmstat` at `hypervisor>` and verify `[0]`, `[1]`, and `[2]` all show `VM_RUNNING`. To restart a Linux VM cleanly, run `vmkill 1` (or `2`), wait for acknowledgement, then repeat `vmcreate` / `vmrun`. Exit QEMU with **Ctrl+A**, then **x**.

> These development Linux images have no login challenge. QEMU demonstrates functional coexistence only and does not establish hardware latency bounds.

<details>
<summary>Console shortcuts & interactive shells</summary>

- At `hypervisor>`, run `vmstat 0` for CPU bindings, budget, and exit counters, or `cpustat` for per-pCPU and per-vCPU runtime, ready-wait, exit, TLBI, and wakeup counters.
- At VM0 `ash>`, run `rtctl` (e.g. `rtctl ps`, `rtctl rescue`) and `rttest` for built-in tests. `rttest demo log [N]` accepts 1–64 repetitions (default 1). Privileged requests require **Ctrl+G** confirmation (**Ctrl+C** denies).
- `hypervisor>` and `rescue>` support `help` and `help keys` for history, Tab completion, cursor movement, and **Ctrl+C** safe-point interrupts.
- Press **Ctrl-^**, then **0**, **1**, **2**, or **h** to switch consoles directly.

</details>

<details>
<summary>Lightweight 4-core mode without downloading Linux (run-lite)</summary>

To inspect EL2 and VM0 quickly without fetching Linux sources, boot the 4-core fixture with a bare-metal VM1:

```bash
# Docker
scripts/container.sh build
scripts/container.sh run-lite

# Native Linux
make ESHINE_PROFILE=4c run-lite
```

`Linux Image absent` and `initramfs absent` messages are expected on a fresh checkout. Enter `vmcreate 0`, `vmrun 0`, wait for `init: inittab processed`, and enter `vmconsole 0`. Without BusyBox built, VM0 opens `rescue>`: run `hello` and expect `run: exited code=0`.

For 4c smoke, prepare musl and BusyBox first. Only preparation needs network access on a cache miss. The second command repacks VM0 RAMFS and checks for `ash>` in gate 06.

```bash
ESHINE_CONTAINER_NETWORK=bridge scripts/container.sh make prepare-smoke
scripts/container.sh make verify-fast
```

Alternatively, `scripts/container.sh selftest` builds the toolchain image and runs both steps. On native Linux use `make prepare-smoke && make verify-fast`.

</details>

<details>
<summary>Troubleshooting & clean targets</summary>

- If `gate 06` reports `unexpected rescue`, check that the image includes `/bin/busybox`, run `make prepare-smoke` and re-run `make verify-fast`.
- If Ubuntu QEMU reports missing `efi-virtio.rom`, install `ipxe-qemu`.
- If a long checkout path triggers `AF_UNIX path too long`, run `ESHINE_RUN_DIR=.work/run make verify-fast`.
- Each configuration owns `build/<board>/<profile>/`, including `resources/`, `ramfs.cpio` for RTOS builds, and compiler settings. I/O builds use `io-test`, `io-wrap` or `io-linux` in place of the profile. EL2 and wrap logs go to unique directories under `ESHINE_LOG_DIR` (default `.work/logs`).
- Run `make clean` separately with the same board, profile and I/O options to remove only that configuration. For example, `make ESHINE_IO_LINUX=1 clean` keeps the ordinary 8c4g build. For the wrap build, use `make ESHINE_IO_TEST=1 ESHINE_IO_WRAP=1 clean`. The wrap flag alone is rejected. Shared tools and root-level 4c image copies remain. `make distclean` removes the entire `build/` tree, generated RAMFS/BusyBox files, root images, host test outputs, and link maps while keeping downloads, external dependency builds, logs, and shipped binaries.
- If `run-lite` or `scripts/container.sh` is missing, verify you are on `master` (release tag `v26.10` predates both; use `v26.12` or `master`).

</details>

<a id="5-minute-code-reading-map"></a>

## Explore the code

Read the core execution paths directly:

- **Boot EL2 and configure Stage-1 page permissions**
  <br>[start.S](hypervisor/arch/arm64/start.S) → [el2_mmu.c](hypervisor/arch/arm64/mm/el2_mmu.c)
- **Trace a revoked Stage-2 mapping to a guest fault**
  <br>[vm.c](hypervisor/kernel/vm/vm.c) → [stage2.c](hypervisor/arch/arm64/mm/stage2.c) → [exceptions.c](hypervisor/kernel/exceptions.c)
- **Follow a virtual interrupt (vGICv3)**
  <br>[vgic.c](hypervisor/drivers/irqchip/vgic.c)
- **Route DMA & MSI-X for device passthrough (SMMUv3 / GICv3 ITS)**
  <br>[smmu.c](hypervisor/io/smmu.c) → [its.c](hypervisor/io/its.c) → [passthrough.c](hypervisor/io/passthrough.c)
- **Start VM0, schedule tasks, and isolate EL0 processes**
  <br>[rt_main.c](rtos/kernel/rt_main.c) → [rt_sched.c](rtos/kernel/rt_sched.c) → [rt_as.c](rtos/mm/rt_as.c)

Also available: [docs/code-walkthrough.md](docs/code-walkthrough.md) *(in Chinese; written against historical 4c baseline `ce872e3` from EL2 reset to `run /bin/hello` on VM0)*.

## Verification

In the 4c test fixture, VM1 runs the bare-metal test guest. Use `help` for diagnostics. Gate 20 checks input rejection and the terminal `el1fault` probe. Gate 66 checks nested priority, pause and resume inside an IRQ, and delivery plus drop accounting for 72 SPIs. A timeout or malformed block completion disables the queue until guest restart. A successful sector read must return 512 bytes plus a status byte.

VM0 user IPC uses opaque handles. Fork inherits client connections and message queue handles. Removing a queue name leaves existing handles usable. Queue priorities use all 32 bits. Channel names longer than 47 bytes are rejected. Channel administration stays with the creator process, and only the receiving task can reply. Use file descriptors for device services. See the [IPC authorization matrix](docs/rtos-ipc.md).

VM0 applies CPU affinity at the next return to user mode. Raw `exit` (93) ends only the calling thread, even for the leader. Use `exit_group` (94) from any member to terminate the process. See [task lifetime and Gate 26](docs/rtos-lifetime.md).

VM0 checks pending signals on return to user mode, including after an interrupt. SIGKILL cannot be masked. Job control is unavailable and SIGSTOP returns ENOSYS. See [signal and fault handling](docs/rtos-signals.md).

Additional design contracts: [file-service message capacities](docs/rtos-service-abi.md), [VM0 MMU & ASID lifecycle](docs/rtos-mmu.md), and [EL2 Stage-2, exception attribution, and resource isolation](docs/el2-isolation.md).

[GitHub Actions](https://github.com/eshine-os/eshine-os/actions/workflows/ci.yml) reports strict CI status by commit (`skip=0`, `blocked=0`, `flaky=0`). List all [72 regular and 2 heavy release gates](tools/verify/) with `python3 tools/verify/gate_suite.py --list`. See [gate evidence and timeout semantics](docs/gate-evidence.md) for preflight contracts, timeout caps, and compiler baselines.

| Command | Scope | Notes |
| --- | --- | --- |
| `make verify-fast` | 4 smoke checks | Run `make prepare-smoke` first; Docker: `scripts/container.sh make verify-fast` |
| `make verify-8c4g` | Gates 72–74 (`8c4g`) | Run `scripts/bootstrap.sh --fetch` once first; Docker: `scripts/container.sh bootstrap && scripts/container.sh verify --suite 8c4g --strict-artifacts` |
| `make verify` | 72 regular checks | Matches all three CI shards combined (uses `4c` fixture where required) |
| `make verify-heavy` | Gates 55, 56 | Heavy release checks |
| `make verify-all` | All 74 checks | Full regular + heavy suite |

Gate 56 requires a local toolchain image. Run `scripts/container.sh build` first or select an existing image with `ESHINE_CONTAINER_IMAGE`.

Run `make host-test` to check child cleanup after HAM setup fails and interrupted waits during supervision. The [test matrix](tests/README.md) lists offline checks and guest prerequisites. Optional [three-domain experiments](tests/README.md#three-domain-experiments) cover 8c4g recovery and wake latency, plus a persistent 4c soak fixture. They run separately from CI.

Key individual gates:

- [Gate 19](tools/verify/gatesuite/gates/rtos.py) — RTOS EL0 `W^X` enforcement (also enforced at EL2).
- [Gate 24](tools/verify/gatesuite/gates/dual.py) — Stage-2 fault address and syndrome after revocation.
- [Gate 60](tools/verify/gatesuite/gates/fault_recover.py) — Both guests running after watchdog-triggered VM1 recreation.
- [Gate 63](tools/verify/gatesuite/gates/ham_policy.py) — VM0 restarts a failing service once and stops after the second failure.
- [Gate 64](tools/verify/gatesuite/gates/vm2_io.py) — VM2 persistent disk readback after a cold boot.
- [Gates 72–74](tools/verify/gatesuite/gates/full_linux.py) — `8c4g` full userland layout (72), dual Linux boot with isolated writable roots (73), and VM0 high-resolution timer test alongside a VM1 FIFO priority 50 task under VM2 CPU load (74; QEMU timing samples do not establish hardware latency bounds).

<a id="revoke-vm1-access-and-observe-the-fault"></a>

### Stage-2 fault isolation

[Watch the 4c fault isolation replay](https://www.eshine-os.org/assets/demo-security.v7.mp4)

1. Use the 4c `run-lite` session with VM0 running. At `hypervisor>`, run `vmcreate 1` then `vmrun 1`, and wait for `[vm1] uart irq on`.
2. Enter `vmconsole 1` (press Enter if hidden). At `vm1>`, run `xvm` and expect `xvm: acked`. Return to EL2 with **Ctrl+]**.
3. Run `xvmacl 1 off`. After `xvm: window revoked`, re-enter `vmconsole 1` and run `xvm` again.
4. The revoked access triggers a Stage-2 fault. Return to EL2 and run `vmstat`: expect `[0] VM_RUNNING` and `[1] VM_DEAD`.

Reproduce Gates 24 and 60 directly after the lightweight build:

```bash
python3 tools/verify/gate_suite.py --gates 24,60 --strict-artifacts
```

### NVMe passthrough

Optional SMMUv3 + GICv3 ITS passthrough checks run **outside the 74 CI gates**. They require QEMU with TCG, SMMUv3 Stage-2, GICv3 ITS, NVMe, and the `log` trace backend (tested on QEMU 11.2.0), plus `dtc` and `fdtget`.

| Script | What it exercises |
| --- | --- |
| `scripts/container.sh make -f scripts/checks/qemu-io/minimal.mk` | Run the host queue model and build the wrap and dual-Linux EL2 images. |
| `bash scripts/checks/qemu-io/wrap.sh` | Independent QEMU 11.2.0 run with 64 extra FLR cycles. Checks 402 SMMU commands, 67 attributed events and 397 ITS commands. Raw trace and serial log stay in `${ESHINE_LOG_DIR}/io-wrap.*/`. |
| `bash scripts/checks/qemu-io/el2.sh` | Separate `build/qemu_virt/io-test` image with two minimal EL1 guests, private BARs, denied DMA checks, mapping revocation, controller reset, PCI FLR, and reattachment. |
| `make prepare-8c4g && bash scripts/checks/qemu-io/kernels.sh && bash scripts/checks/qemu-io/linux.sh` | Concurrent dual-Linux (`ESHINE_IO_LINUX=1`) NVMe passthrough with two disposable 32 MiB disks, PSCI reboot recovery, in-flight 128 KiB direct read drain + FLR on `vmkill 1`, and offline `ioswap`. |
| `bash scripts/checks/qemu-io/run.sh` | Standalone Linux 6.6 + QEMU model check (does not exercise EL2 passthrough). |

In the dual-Linux fixture, teardown collects translation faults by physical SID. A fault freezes its owner at retirement, as does a failed drain or FLR. EL2 retains RAM, page tables, ITS routing and the device, blocks recreation and swap, and leaves the peer running. Unknown shared queue state triggers a shutdown request.

<details>
<summary>NVMe passthrough test details & ioswap semantics</summary>

- **Minimal EL2 test (`el2.sh`):** Seven Identify commands exercise both directions of denied DMA, mapping revocation, controller reset, PCI FLR, peer operation during detach, and reattachment. Expect three translation faults and virtual SPIs 80 and 81 isolated to their respective guests. Synthetic PCI checks cover missing FLR capability, pending transactions, and reset timeout. Assumes drained queues and synchronous QEMU reset semantics.
- **Concurrent Linux test (`kernels.sh` + `linux.sh`):** Copies configured kernels under `$ESHINE_WORK/io-linux` with PCI, MSI, and NVMe built in. Before Linux starts, two denied DMA probes verify SMMU events and peer memory protection. During `vmkill 1` on a throttled 128 KiB direct read, traces must show the NVMe callback after MSI-X masking and before disabling bus mastering; EL2 retains old DMA mappings until drain and FLR complete, then tears down the ITS route and SMMU mapping while VM2 continues I/O.
- **`ioswap` host command:** Present in the `ESHINE_IO_LINUX=1` image only. Exchanges the two NVMe controller assignments only after both Linux slots reach `VM_DEAD` with no pending restart (`vmkill 1`, `vmkill 2`, `ioswap`, then recreate and run). **Disk contents transfer to the new owner** — use disposable disks only.
- **Known bounds:** Relies on QEMU NVMe controller disable/reset semantics. Does not cover live hotplug, media sanitization, physical bus timing, or interrupted write durability.

</details>

<details>
<summary>Additional QEMU profiles & interference soak (<code>8c</code>, <code>8c1g</code>, <code>12c8g</code>, <code>dual_soak.py</code>)</summary>

- `make resources` validates the default `8c4g` layout in [resources.py](scripts/build/resources.py) without compiling; generated headers, `report.json`, `layout.ld`, `qemu.args`, and `rk3588.args` live under `build/qemu_virt/8c4g/resources/`.
- `ESHINE_PROFILE=8c` — 8 physical CPUs, 512 MiB (VM0: 0,3; VM1 shares CPU0; VM2: 1,2; CPUs 4–7 idle). Verify with `make ESHINE_PROFILE=8c && ESHINE_PROFILE=8c python3 tools/verify/gate_suite.py --gates 52 --strict-artifacts`.
- `ESHINE_PROFILE=8c1g` — Dual Linux with 128 MiB each and the minimal static initramfs (ordinary kernel in both slots). Override kernels/initramfs via `ESHINE_LINUX_IMAGE`, `ESHINE_INITRAMFS`, `ESHINE_VM1_LINUX_IMAGE`, `ESHINE_VM1_INITRAMFS` (zero text offset, 2 MiB-aligned, Image ≤ 64 MiB; initramfs ≤ 64 MiB on `8c4g`, ≤ 8 MiB on `8c1g`).
- `ESHINE_PROFILE=12c8g` — Isolated 12-core / 8 GiB profile under `build/qemu_virt/12c8g/` (36-bit guest IPA, VM1/VM2/XVM backed above 4 GiB, CPUs 4–11 idle).
- `python3 tools/verify/dual_soak.py --rounds 1` — Optional `8c1g` interference and teardown/reclamation soak (reports VM2 200×1 ms sleep statistics, `peer_wakes`, `peer_irq_delta`, and `vms2` Stage-2 page reclamation across VM kill/rebuild). Serial logs saved under `ESHINE_WORK`. QEMU timings establish no hardware latency bound.

</details>

## Limitations & roadmap

- **Hardware validation pending:** All CI and passthrough checks run on QEMU `virt`. RK3588 builds and boot bundles are documented in [docs/rk3588.md](docs/rk3588.md); physical boot and latency measurements on RK3588 and Raspberry Pi 5 remain open.
- **Certification status:** ASIL (ISO 26262) and CAL (ISO/SAE 21434) labels describe design targets only. Formal third-party certification has not started.
- **Passthrough bounds:** The optional NVMe fixtures rely on QEMU 11.2.0 disable/reset semantics and do not yet cover live hotplug, media sanitization, physical bus timing, or power-loss write durability.
- **Network gate note:** Gate 65 (private interface isolation during external ping) hit a Linux SMP startup paging fault on QEMU 8.2.2 in a 2026-12-19 run; CI runs on QEMU 10.2.1.

## Contributing and licensing

[Discussion #8](https://github.com/eshine-os/eshine-os/discussions/8) · [Good first issues](https://github.com/eshine-os/eshine-os/issues?q=is%3Aissue%20is%3Aopen%20label%3A%22good%20first%20issue%22) · [Issues](https://github.com/eshine-os/eshine-os/issues)

English and Chinese are welcome. Before opening a pull request, run `make prepare-smoke && make verify-fast` and [sign off your commits](CONTRIBUTING.md) (`git commit -s`).

- `GPL-2.0-only` — `hypervisor/`, `rtos/`, `linker.ld`, `tools/dtb/*`
- `GPL-2.0-only OR BSD-2-Clause` — shared ABI (`common/`, `guest/include/*.h`, `guest/drivers/`)
- `BSD-2-Clause` — standalone EL0 programs in `userland/`, tools, scripts, examples, and documentation

See [LICENSE](LICENSE), [LICENSING.md](LICENSING.md), [NOTICE](NOTICE), and the [third-party ledger](3rd/LEDGER.md). Original project code in tags `v26.10` and `26.11-*` retains its Apache-2.0 license.

[Third-party inputs](3rd/LEDGER.md) include full musl and trimmed cJSON and zlib. Run `python3 tools/sbom-check.py` to check pins, notices, and license text hashes. Run `scripts/bootstrap.sh --check` to check recipe stamps and required installed files. Run `scripts/bootstrap.sh --fetch` to restore missing libraries or headers and refresh changed dependencies. Each rebuild verifies the archive before extracting into a fresh directory. The full Linux image records the actual loader and library hashes in `/etc/glibc-runtime`. For a custom cross libc, set `GLIBC_COPYRIGHT` to its package copyright file.

[Version](VERSION) · [Releases](https://github.com/eshine-os/eshine-os/releases) · [Gitee mirror](https://gitee.com/eshine-os/eshine-os)

底层之光，守护生命 · The light beneath, guarding life.

See the [Yocto layer guide](meta-eshine/README.md) for the 4c recovery release, optional developer rootfs and Gate 55.
