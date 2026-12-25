<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 Julian Chu -->

# eshine-os

eshine-os runs its own SMP RTOS alongside two Linux 6.6 guests by default on QEMU `virt`. Its ARM64 Type-1 hypervisor uses Stage-2 page tables at EL2 to isolate guest memory.

[Quick start](#quick-start) · [Stage-2](#stage-2-fault-isolation) · [Design](#system-architecture) · [中文](https://www.eshine-os.org/zh/)

[![CI](https://github.com/eshine-os/eshine-os/actions/workflows/ci.yml/badge.svg?branch=master)](https://github.com/eshine-os/eshine-os/actions/workflows/ci.yml)
[![Green suite and commit](https://www.eshine-os.org/ci/badge)](https://www.eshine-os.org/#verification)

## QEMU demos

[![Two Linux guests exchange NVMe controllers after both stop](https://www.eshine-os.org/assets/demo-nvme.v1.gif)](https://www.eshine-os.org/assets/demo-nvme.v1.mp4)

**[Watch the 24-second replay](https://www.eshine-os.org/#panel-nvme)** · [Run the NVMe test](#nvme-passthrough)

VM2 keeps doing I/O while EL2 stops VM1 with a read in flight. Once both guests stop, EL2 swaps their controllers. Each guest then reads the other disk’s data. This edited serial replay comes from the optional 8c4g test on QEMU 11.2.0 at `97d74b9`.

## Default QEMU configuration

The default `8c4g` profile uses eight CPUs and 4 GiB of RAM. CPUs 6 and 7 remain idle.

| Guest | System | Physical CPUs | Private RAM |
| --- | --- | --- | --- |
| VM0 | SMP RTOS | 0, 3 | 16 MiB |
| VM1 | Linux 6.6-rt15 with PREEMPT_RT | 4, 5 | 1 GiB |
| VM2 | Standard Linux 6.6 | 1, 2 | 1 GiB |

[Watch all three guests boot](https://www.eshine-os.org/#panel-boot) · [Watch both real-time domains under load](https://www.eshine-os.org/#panel-rt) · [Reproduce the checks](#verification)

Run `make run` on native Linux or `scripts/container.sh build` followed by `scripts/container.sh run` in Docker. At `hypervisor>`, enter `vmcreate 0` and `vmrun 0`. Repeat for 1 and 2, waiting for each guest to boot. Enter `vmconsole 1` to inspect VM1 and press **Ctrl+]** to return to EL2. All three guests can run the [same static musl binary](tools/ramfs/bin/hello).

## Quick start

### 1. Boot the 4c test fixture without downloading Linux

Clone the [master branch](https://github.com/eshine-os/eshine-os/tree/master) ([27.04-dev](VERSION)).

`git clone https://github.com/eshine-os/eshine-os.git`

Run Docker in an interactive terminal. To use the prebuilt toolchain, run `scripts/container.sh pull` inside the checkout and follow the printed command. To build locally, use the commands below.

```bash
cd eshine-os
scripts/container.sh build
scripts/container.sh run-lite
```

On a fresh checkout, `Linux Image absent` and `initramfs absent` are expected. The container run-lite shortcut uses the four-core fixture with a bare-metal VM1. Only VM2 needs those files.

<details>
<summary>Podman or native Linux</summary>

For Podman, export `ESHINE_CONTAINER_ENGINE=podman` before running the container commands.

For native Linux, install Git, Make, Python 3, AArch64 GCC and binutils, `dtc` and `qemu-system-aarch64`. See the [Ubuntu packages](docker/Dockerfile.build). CI uses QEMU 10.2.1.

Run `make clean` for the selected profile. Run `make distclean` separately to remove the entire `build/` tree across all boards and profiles, root images, generated RAMFS files (including BusyBox), temporary source-tree files, host test outputs and demo link maps. It keeps shipped binaries, external dependency builds, downloads, logs and backups. Rebuild BusyBox before running the smoke suite.

Run `make resources` to validate the default 8-core, 4 GiB layout in `scripts/build/resources.py` without compiling. Normal builds do this automatically. The generated platform and domain headers and `report.json` live under `build/qemu_virt/8c4g/resources/8c4g/`. The linker uses `layout.ld` from the same directory. Builds check each guest DTB against its RAM, CPU and device layout. Both Linux device trees use the generated RAM and initrd ranges. QEMU launchers and packaging use `qemu.args` for machine options, loader addresses and size limits. RK3588 packaging uses `rk3588.args` and the board-specific binaries. Rebuild the images after changing the layout.

On native Linux, `make ESHINE_PROFILE=8c run` boots QEMU with eight physical CPUs and 512 MiB. VM0 keeps CPUs 0 and 3, VM1 shares CPU0 and VM2 keeps CPUs 1 and 2. CPUs 4–7 report `idle` and wait for interrupts. The eight-core build lives under `build/qemu_virt/8c/` and leaves the default images untouched. Use `make ESHINE_PROFILE=8c` followed by `ESHINE_PROFILE=8c python3 tools/verify/gate_suite.py --gates 52 --strict-artifacts` for the three-guest boot check. For high-PA and multi-window Stage-1/Stage-2 testing, `make ESHINE_PROFILE=12c8g` builds an isolated 12-core, 8 GiB QEMU profile under `build/qemu_virt/12c8g/` (36-bit guest IPA, VM1/VM2/XVM backed above 4 GiB, CPUs 4–11 idle). RK3588 remains four-core.

For dual Linux, run `make run` (default `8c4g`, requires `patch`, `xz-utils`, `dtc` and `libc6-dev-arm64-cross`). Each guest has 1 GiB of private RAM and its own writable, volatile root. The [Linux userland builder](scripts/build/build-full-initramfs.sh) builds BusyBox 1.36.1 with glibc, init, syslogd, a serial root shell and the default applets except tc. It mounts proc, sysfs, devtmpfs, devpts and a tmpfs for /run. At each shell, try `ps`, `free`, `busybox --list` and `/bin/hello`. This development image has no login challenge. Use `make run-lite` to reuse existing images.

For the smaller dual Linux layout with the minimal static initramfs, use `make ESHINE_PROFILE=8c1g run`. Each Linux guest gets 128 MiB. Both layouts use the same CPU assignment. VM0 keeps CPUs 0 and 3. VM1 owns CPUs 4–5 and VM2 owns CPUs 1–2. VM1 has no XVM or network access. VM2 retains the network and optional persistent disk.

On 8c4g, VM0 runs the SMP RTOS, VM1 runs Linux 6.6-rt15 with PREEMPT_RT and VM2 runs ordinary Linux 6.6. The [RT builder](scripts/build/build-linux-rt.sh) checks the kernel and patch downloads and builds a separate kernel for VM1. Run `uname -r` in both guests. In VM1, `cat /sys/kernel/realtime` should print 1. Use `chrt -f 50 sh -c 'chrt -p $$'` to check FIFO scheduling. QEMU demonstrates functional coexistence only.

On 8c1g both guests use the ordinary kernel. Set `ESHINE_LINUX_IMAGE` to override the ordinary kernel and `ESHINE_INITRAMFS` to override the shared root image. VM1-specific overrides `ESHINE_VM1_LINUX_IMAGE` and `ESHINE_VM1_INITRAMFS` take precedence in either profile. Use an Image with a zero text offset, loaded at the 2 MiB-aligned RAM base. The Image must fit in 64 MiB. The initramfs limit is 64 MiB on 8c4g and 8 MiB on 8c1g.

For an optional interference and recovery run, build with `make ESHINE_PROFILE=8c1g all`, set the Linux Image variables above, then run `python3 tools/verify/dual_soak.py --rounds 1` from the repository root on Linux. This uses `aarch64-linux-gnu-gcc` and replaces both initramfs inputs for this run only. Use kernels with PL011 console and the two-CPU SMP boot message shown by Linux 6.6. Keep the printed serial log directory under `ESHINE_WORK` (default `.work`) and capture stdout for comparisons.

Each round reports VM2's maximum and nearest-rank p50, p95 and p99 elapsed times across 200 relative 1 ms sleeps (including the requested sleep) under three VM1 conditions. VM1 first waits for input, then repeatedly requests 100 µs sleeps, then updates an 8 MiB buffer at 64-byte intervals. `peer_wakes` counts completed sleeps between VM1 console samples. `peer_irq_delta` counts all VM1 IRQ traps observed by EL2 around the VM2 measurement, including console switching and sample output. The serial log preserves all 200 elapsed times in acquisition order after each measurement. Neither counter measures IRQ latency.

The script kills and rebuilds each Linux VM, checking that its peer responds before and after reboot. It reads `vms2` to verify that killing a VM returns its Stage-2 table pages and that rebuilding it restores the initial table count and pool usage. Increase `--rounds` for repeated recovery. QEMU timings establish no hardware latency bound.

At the host prompt, issue `vmcreate 1`, `vmrun 1`, then repeat for VM2. To restart VM1, issue `vmkill 1`, wait for the kill acknowledgement, then repeat its create and run commands. EL2 reloads that slot from a private boot reservation. Check VM2 with `vmconsole 2` and press Ctrl+] to return. Reverse the IDs to restart VM2. Use the original profiles for bare-metal VM1 fault injection.

For the Linux-free quick start below, run `make ESHINE_PROFILE=4c run-lite`. The smoke suite, bare-metal fault tests and release package use 4c. The regular CI suite covers both profiles.

</details>

### 2. Run the RTOS example

1. At `hypervisor>`, enter `vmcreate 0`, then `vmrun 0`.
2. Wait for `init: inittab processed`. Enter `vmconsole 0`. Press Enter if the prompt is hidden.
3. On a fresh `run-lite` checkout (without `/bin/busybox`), VM0 enters `rescue>`; enter `hello` and check for `run: exited code=0`. Once BusyBox is built, VM0 boots directly into `ash>`, where you can run `/bin/hello` and common working-directory and RAMFS file commands (`cd`, `pwd`, `ls`, `mkdir`, `rm`, `cp`, `mv`, `touch`, `stat`, `sync`, redirection and pipes).
4. Press **Ctrl+]** to return to EL2. Run `vmstat` and check for `[0] VM_RUNNING`.

Leave VM0 running for the [Stage-2 test](#stage-2-fault-isolation), or exit QEMU with **Ctrl+A**, then **x**.

<details><summary>Console shortcuts and interactive shell</summary>

- At `hypervisor>`, run `vmstat 0` for CPU bindings, budget and exit counters, or `cpustat` for per-pCPU and per-vCPU runtime, ready-wait, exit, TLBI and wakeup counters.
- At `ash>`, run `rtctl` for runtime queries/control (e.g. `rtctl ps`, `rtctl rescue`) and `rttest` for built-in tests; privileged requests require explicit **Ctrl+G** confirmation (**Ctrl+C** denies).
- `hypervisor>` and `rescue>` support `help` and `help keys` for history, Tab completion, cursor movement and the **Ctrl+C** safe-point interrupt.
- Press **Ctrl-^**, then **0**, **1**, **2** or **h** to switch consoles.

</details>

### 3. Check your setup

Gate 06 checks VM0's default `ash>` prompt, so build BusyBox once first (`scripts/container.sh tools/deps/build-busybox.sh`, or `tools/deps/build-busybox.sh` on native Linux; `make run` / `scripts/bootstrap.sh --fetch` also builds it). Then in a host terminal at the repository root, run `scripts/container.sh make verify-fast` or `make verify-fast` on native Linux. Expect **4/4 passing**.

<details><summary>Troubleshooting boot and smoke tests</summary>

- If <code>run-lite</code> or <code>scripts/container.sh</code> is missing, check your branch. These examples use master. The first release, v26.10, predates both.
- If gate 06 reports <code>unexpected rescue</code>, build <code>/bin/busybox</code> with <code>tools/deps/build-busybox.sh</code> and re-run <code>make verify-fast</code>.
- If Ubuntu QEMU cannot find <code>efi-virtio.rom</code>, install <code>ipxe-qemu</code>.
- If a long checkout path causes <code>AF_UNIX path too long</code>, run <code>ESHINE_RUN_DIR=.work/run make verify-fast</code> from the repository root on native Linux.

</details>

### 4. Optional — run the same binary on Linux

Start a new session with `scripts/container.sh run` or `make run` on native Linux. The first run builds Linux 6.6, musl, BusyBox and the initramfs. Source downloads show progress on interactive terminals, resume partial `.part` files after interruption, and fall back across pinned mirrors in `tools/artifacts.json` before verifying SHA-256 checksums. Set `ESHINE_DOWNLOAD_DIR` to reuse an existing download directory, `ESHINE_FETCH_MIRROR` to prepend a custom mirror base URL, or `https_proxy` / `ESHINE_PROXY` to route downloads through a proxy on the first attempt. The [initramfs builder](scripts/build/build-full-initramfs.sh) copies VM0's `/bin/hello` into VM2.

1. Repeat step 2 (with BusyBox built, VM0 boots directly into `ash>` for `/bin/hello`) and leave VM0 running. At `hypervisor>`, enter `vmcreate 2`, then `vmrun 2`.
2. Wait for `Linux userland ready`. Enter `vmconsole 2` and press Enter to reveal `~ #`.
3. Run `/bin/hello` and compare the greeting with VM0's.
4. Press **Ctrl+]** and run `vmstat`. Both `[0]` and `[2]` should show `VM_RUNNING`.

<a id="revoke-vm1-access-and-observe-the-fault"></a>

## Stage-2 fault isolation

[Watch the 4c fault isolation replay](https://www.eshine-os.org/assets/demo-security.v7.mp4)

1. Use the 4c run-lite session from step 2 with VM0 running. At `hypervisor>`, enter `vmcreate 1`, then `vmrun 1`. Wait for `[vm1] uart irq on`.
2. Enter `vmconsole 1`. Press Enter if the prompt is hidden. At `vm1>`, run `xvm` and wait for `xvm: acked`. Press **Ctrl+]** to return to EL2.
3. Run `xvmacl 1 off`. After `xvm: window revoked`, enter `vmconsole 1`, press Enter for `vm1>`, and run `xvm` again.
4. The access triggers a Stage-2 fault. Press Enter and run `vmstat` at EL2. Look for `[0] VM_RUNNING` and `[1] VM_DEAD`.

[Gate 24](tools/verify/gatesuite/gates/dual.py) checks the fault address and syndrome. [Gate 60](tools/verify/gatesuite/gates/fault_recover.py) separately checks that both guests run after EL2 recreates VM1 on watchdog timeout.

After the lightweight build, run both checks from the repository root. Expect **2/2 passing**.

```bash
python3 \
  tools/verify/gate_suite.py \
  --gates 24,60 \
  --strict-artifacts
```

## System architecture

ASIL (ISO 26262) and CAL (ISO/SAE 21434) levels are design targets. Formal third-party certification has not started.

![EL2 isolates the VM0 RTOS, VM1 PREEMPT_RT and VM2 Linux on ARM64](https://www.eshine-os.org/assets/architecture.v8.svg)

Build-time resource definitions in [resources.py](scripts/build/resources.py) generate the platform and domain headers, linker layout, and QEMU/RK3588 launch arguments while validating each guest DTB. The same source builds the default 8c4g configuration, the four-core fixture, an isolated eight-core profile (`ESHINE_PROFILE=8c`), and a scalable 12-core / 8 GiB profile (`ESHINE_PROFILE=12c8g`) with high-PA backing above 4 GiB, waking idle secondary cores via directed GICv3 SGIs. At EL2, Stage-1 MMU maps multiple RAM and device windows from a bounded page-table pool using hardware `PARange` for `TCR_EL2.PS`, while Guest Stage-2 supports multi-window memory and passthrough devices, variable IPA widths (32–39 bits via per-VM `VTCR_EL2`), and transactional allocation with teardown reclamation from a bounded pool. The hypervisor also preserves full guest EL1/EL0 register context across vCPU switches, decouples console focus from scheduling eligibility, reserves hardware VMID 0 to avoid redundant switch-time TLB invalidations, and reports per-pCPU and per-vCPU runtime counters through `cpustat`.

VM0 runs on two vCPUs with BusyBox `ash` as its default shell (supporting per-process working directories and common RAMFS file/directory commands, redirection and pipes), controlled `rtctl`/`rttest` admin requests gated by per-request operator confirmation, and a minimal `rescue>` fallback when BusyBox is absent. It can save thread state in an [ELF core dump](rtos/diag/rt_crash.c) and retain a panic summary across restarts. VM2 uses separate virtio-net interfaces for private traffic with VM0 and external traffic.

The [RK3588 guide](docs/rk3588.md) covers the build and boot bundle. On-board boot and latency measurements remain open.

## Verification

[GitHub Actions](https://github.com/eshine-os/eshine-os/actions/workflows/ci.yml) reports results by commit. Run `python3 tools/verify/gate_suite.py --list` to inspect the [72 regular checks and two heavy release checks](tools/verify/).

On native Linux, run `scripts/bootstrap.sh --fetch` once to prepare the ordinary kernel, musl and BusyBox. Then run `make verify-8c4g` to build the RT kernel and full initramfs and run [gates 72–74](tools/verify/gatesuite/gates/full_linux.py). In Docker, use `scripts/container.sh bootstrap` followed by `scripts/container.sh verify --suite 8c4g --strict-artifacts`.

| Gate | Required evidence |
| --- | --- |
| 72 | Eight CPUs, 4 GiB, both kernel slots, a 64 MiB root image, ARM64 binaries, the glibc loader, init and syslogd |
| 73 | Both Linux guests boot with two CPUs and 1 GiB each. Both run init, syslogd and `/bin/hello`, and writes to one root stay private. |
| 74 | VM0 passes its high-resolution timer test while VM1 runs a FIFO priority 50 task at 10 ms intervals and two VM2 workers accumulate CPU time. All three guests remain running after cleanup. |

Gate 74 reports wake-up lateness for the last 100 absolute deadlines on VM1. These QEMU observations do not establish hardware latency limits.

`make verify` runs the same 72 checks as the three CI shards combined. The 69 existing checks retain the 4c fixture where needed, including VM1 fault injection and the small VM2 root image. `make verify-fast` runs four smoke checks. `make verify-heavy` runs the two release checks (55 and 56). `make verify-all` runs all 74. A missing, skipped, blocked or flaky result fails strict CI.

### NVMe passthrough

Run [`bash scripts/checks/qemu-io/el2.sh`](scripts/checks/qemu-io/el2.sh) for the optional **EL2 PCIe passthrough test**. It builds a separate image in `build/qemu_virt/io-test` with the AArch64 cross toolchain, dtc and fdtget. Use a QEMU build with TCG, SMMUv3 Stage-2, GICv3 ITS, NVMe and the log trace backend (tested with 11.2.0). The test checks the generated machine DTB before boot and compares the serial results with QEMU translation and ITS traces.

Two minimal EL1 guests take turns on one CPU in the VM1 and VM2 slots. Each drives its own diskless NVMe controller through a private BAR mapping. EL2 controls PCI configuration, MSI-X tables, DMA mappings and LPI routing. Seven Identify commands exercise both directions of denied DMA, mapping revocation, controller reset, PCI function-level reset (FLR), peer operation during detach and reattachment to the original owner. Expect three translation faults and virtual SPIs 80 and 81 only in their respective guests. This fixed test runs outside the 74 gates. It leaves the normal RTOS and dual Linux boot unchanged. The test checks the FLR configuration write and device reset trace, then verifies MSI-X is disabled before reuse. Synthetic PCI configuration checks cover missing FLR support, pending transactions and reset timeout. The test assumes drained queues and synchronous QEMU reset semantics. It does not cover concurrent Linux drivers, in-flight teardown or physical hardware.

For **concurrent Linux NVMe passthrough**, prepare the 8c4g kernels and full initramfs with `make prepare-8c4g`. Run [`bash scripts/checks/qemu-io/kernels.sh`](scripts/checks/qemu-io/kernels.sh) to copy both configured Linux trees under `$ESHINE_WORK/io-linux` and build PCI, MSI and NVMe into each kernel. Allow space for two kernel builds. Then run [`bash scripts/checks/qemu-io/linux.sh`](scripts/checks/qemu-io/linux.sh) with the same QEMU features as the EL2 test. It builds a separate `ESHINE_IO_LINUX=1` image, creates two disposable 32 MiB disks and retains the serial log, trace and disks in the printed run directory.

VM0 runs the RTOS. VM1 and VM2 each see one PCI function per boot, private DMA memory and a single MSI-X vector routed through the ITS to virtual SPI 80 or 81. Before Linux starts, two denied DMA probes check the SMMU events and peer memory. Both native drivers then perform direct I/O. The check compares disk contents, DMA translations and interrupt routing, including idle peer counters. VM1 reboots through PSCI and recovers its data while VM2 continues I/O. The host then kills VM1 during a throttled 128 KiB direct read. The trace must show the matching NVMe callback after MSI-X masking and before bus mastering is disabled. EL2 keeps the old DMA mappings until the controller drains and FLR completes, then removes the ITS route and SMMU mapping. The test checks VM2 progress during VM1 downtime and reads back VM1 data after recreation.

The test image adds the host command `ioswap`. It exchanges the two NVMe assignments only after both Linux slots reach VM_DEAD with no pending restart. Run `vmkill 1` and `vmkill 2`, then `ioswap`, then recreate and run both guests. **Disk contents transfer to the new owner.** Use disposable disks only. The check rejects a swap with either guest still running, verifies both serial numbers and existing data after the exchange, then checks new writes, DMA destinations and per-guest interrupts.

This optional fixture runs outside the 74 gates. It relies on QEMU's NVMe controller disable semantics. It does not cover live hotplug, media sanitization, physical bus timing or interrupted write durability.

For a standalone QEMU model check, run [`bash scripts/checks/qemu-io/run.sh`](scripts/checks/qemu-io/run.sh) after building the ordinary Linux 6.6 Image. It needs the AArch64 cross compiler with static libc, cpio and QEMU with SMMUv3, GICv3 ITS and PCIe NVMe (tested on 11.2.0). Linux boots directly with a temporary initramfs. Two diskless controllers exercise DMA isolation, mapping revocation, MSI-X routing and controller reset. Two translation faults are expected. This optional check runs outside the 74 gates and does not exercise EL2 passthrough or physical devices.

- [Gate 19](tools/verify/gatesuite/gates/rtos.py) tests `W^X` in the RTOS. EL0 cannot write executable pages or execute writable pages. EL2 also enforces `W^X`.
- [Gate 63](tools/verify/gatesuite/gates/ham_policy.py) checks that VM0 restarts a failing service once and stops after the second failure.
- [Gate 64](tools/verify/gatesuite/gates/vm2_io.py) checks that VM2 reads back disk data after a cold boot.
- Gate 65 checks for private network traffic during an external gateway ping. On 2026-12-19, Linux on QEMU 8.2.2 reported a paging fault during SMP startup before the ping ran.

## 5-minute code reading map

- **Boot EL2 and set page permissions**
  <br>[start.S](hypervisor/arch/arm64/start.S) → [el2_mmu.c](hypervisor/arch/arm64/mm/el2_mmu.c)
- **Trace a revoked mapping to a guest fault**
  <br>[vm.c](hypervisor/kernel/vm/vm.c) → [stage2.c](hypervisor/arch/arm64/mm/stage2.c) → [exceptions.c](hypervisor/kernel/exceptions.c)
- **Follow a virtual interrupt**
  <br>[vgic.c](hypervisor/drivers/irqchip/vgic.c)
- **Start VM0, schedule tasks and isolate processes**
  <br>[rt_main.c](rtos/kernel/rt_main.c) → [rt_sched.c](rtos/kernel/rt_sched.c) → [rt_as.c](rtos/mm/rt_as.c)

[Walk through the code](docs/code-walkthrough.md) from the first EL2 instruction to running `/bin/hello` on VM0.

## Contributing and licensing

[Discussion #8](https://github.com/eshine-os/eshine-os/discussions/8) · [First issues](https://github.com/eshine-os/eshine-os/issues?q=is%3Aissue%20is%3Aopen%20label%3A%22good%20first%20issue%22) · [Issues](https://github.com/eshine-os/eshine-os/issues)

English and Chinese are welcome. Before opening a pull request, run `make verify-fast` and [sign off your commits](CONTRIBUTING.md).

The hypervisor and RTOS use `GPL-2.0-only`. The shared ABI (`common/` and `guest/include/*.h`) uses `GPL-2.0-only OR BSD-2-Clause`. Standalone EL0 programs in `userland/`, project tools, scripts and examples use `BSD-2-Clause`. See [LICENSE](LICENSE), [LICENSING.md](LICENSING.md), [NOTICE](NOTICE) and the [third-party ledger](3rd/LEDGER.md).

[Mainline version](VERSION) · [Releases](https://github.com/eshine-os/eshine-os/releases) · [Gitee](https://gitee.com/eshine-os/eshine-os). Original project code in `v26.10` and `26.11-*` retains its Apache-2.0 license.

底层之光，守护生命 · The light beneath, guarding life.
