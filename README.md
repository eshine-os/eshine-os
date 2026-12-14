<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 Julian Chu -->

# eshine-os

**[Website](https://www.eshine-os.org/)** · **[中文官网](https://www.eshine-os.org/zh/)** · **[Blog](https://www.eshine-os.org/blog/)** · **[Discussions](https://github.com/eshine-os/eshine-os/discussions)** · **[Contributing](CONTRIBUTING.md)** · **[License](LICENSE)** · **[Licensing](LICENSING.md)** · **[SBOM](3rd/LEDGER.md)**

[![CI](https://github.com/eshine-os/eshine-os/actions/workflows/ci.yml/badge.svg)](https://github.com/eshine-os/eshine-os/actions/workflows/ci.yml)
[![Gates: 54/54 Green](https://img.shields.io/badge/Gates-54%2F54%20Green%20(0%20Quarantined)-1D6838.svg)](https://github.com/eshine-os/eshine-os/actions/workflows/ci.yml)
[![License: GPL-2.0-only / BSD-2-Clause](https://img.shields.io/badge/License-GPL--2.0--only%20%2F%20BSD--2--Clause-blue.svg)](LICENSING.md)
[![Release](https://img.shields.io/badge/Release-v26.10-d9705f.svg)](https://github.com/eshine-os/eshine-os/releases/tag/v26.10)
[![Arch](https://img.shields.io/badge/Target-ARM64%20EL2-2b2b2b.svg)](#system-architecture)

**Open-source ARM64 Type-1 hypervisor and from-scratch SMP RTOS** — running a safety RTOS (`VM0`) and upstream Linux 6.6 (`VM2`) on one machine with a 4-core EL2 Stage-1 MMU, hardware Stage-2 isolation, **Write-XOR-Execute (`W^X` — no page both writable & executable)**, private cross-VM virtio-net UDP, and **54/54** subsystem-named green QEMU gates (**0** quarantined).

> 底层之光，守护生命 · The light beneath, guarding life.
>
> **Reading on mobile?** Browse the [Engineering Blog](https://www.eshine-os.org/blog/), join [GitHub Discussions](https://github.com/eshine-os/eshine-os/discussions), or **Star / Watch → Releases only** to follow Raspberry Pi 5 / RK3588 hardware bring-up.

| **54 / 54 Green** | **EL2 MMU + Stage-2** | **RTOS + Linux 6.6** | **24.4K LOC** |
|---|---|---|---|
| 0 quarantined (`+2` heavy release gates) | 4-core `W^X` (`RO+X` / `RW+XN`), `.ex_table`, `xvmacl` | Private `vmnet` UDP + identical dual-`PT_LOAD` musl ELFs | Clean-room C & ASM · REUSE 3.3 (`GPL-2.0-only` / `BSD-2-Clause`) |

## Live QEMU Demos

### 1. Dual-World Boot (`VM0` RTOS + `VM2` Linux 6.6)
![eshine-os dual-world boot demo](https://www.eshine-os.org/assets/demo-boot.v3.gif)

*EL2 SMP boot → `VM0` RTOS running `/bin/hello` & BusyBox `bsh` → `VM2` Linux 6.6 running the exact same static musl `/bin/hello` → `vmls` shows both `VM_RUNNING`.*

### 2. Hardware Isolation, EL2 MMU & `W^X` Memory Protection (`02.host.mmu`, `19.rtos.uaccess_wx`, `24.dual.stage2_acl`)
![eshine-os hardware isolation and W^X demo](https://www.eshine-os.org/assets/demo-security.v2.gif)

*`el2mmu` 4-core L3 `W^X` (`RO+X` code / `RW+XN` data) → `xvmacl 1 off` traps revoked `VM1` to `VM_DEAD` while `VM0` keeps running → `rtos> secprobe` verifies `access_ok`, `.ex_table`, and Stage-1 `W^X`/TLBI.*
- **Cross-VM Networking (`54.net.vm0_vm2_udp`):** `vmnet on` links `VM0` RTOS and `VM2` Linux 6.6 over private virtio-net UDP (`AF_INET` round-trip verified across socket close).

## System Architecture

![eshine-os mixed-criticality architecture](https://www.eshine-os.org/assets/architecture.v4.png)

| Domain | Target | Status | Core Capabilities |
|---|---|---|---|
| **EL2 Hypervisor** | ASIL-D / CAL-4 | **Implemented** | No host OS; 4-core L3 `W^X` (`RO+X` / `RW+XN`) Stage-1 MMU, 64-bit spinlocks, per-VM Stage-2 (`SH=IS`, `tlbi ipas2e1is`), vGICv3, vtimer, virtio-blk/net, PSCI lifecycle, fail-closed `xvmacl` |
| **VM0 · RTOS** | ASIL-D / CAL-3 | **Implemented** | 2-vCPU SMP kernel: 32-prio bitmap scheduler, Stage-1 `W^X` (`RO+X` / `RW+XN`) + ASID, `.ex_table` uaccess, Send/Recv/Reply IPC, HAM, ramfs/procfs, dual-`PT_LOAD` musl ELFs & `bsh` |
| **VM1 · Cockpit** | QM / CAL-2 | **Reserved** | Bare-metal fault-isolation test guest today (revoked access traps to `VM_DEAD`); slot reserved for Android cluster / IVI |
| **VM2 · Linux** | ASIL-A/B / CAL-2 | **Implemented** | Upstream Linux 6.6 SMP kernel + BusyBox 1.36 initramfs + identical static musl userland |

> **Honest boundary:** ASIL (ISO 26262) and CAL (ISO/SAE 21434) levels are architectural design targets; formal third-party certification has not started.

## How eshine-os Compares

| Project | Architecture & TCB | Built-in SMP RTOS | License | Where `eshine-os` Fits |
|---|---|---|---|---|
| **Xen / KVM** | General-purpose / cloud / auto hypervisors (millions of LOC, Dom0/Linux host) | No | GPLv2 | **6.1K LOC** EL2 hypervisor with no host OS — small enough for one engineer to audit end-to-end |
| **Jailhouse / Bao** | Static-partitioning embedded Type-1 hypervisors in lightweight C | No (bring your own guest) | GPLv2 / Apache-2.0 | Ships an integrated, from-scratch **2-vCPU SMP RTOS (`VM0`)** + shared musl userland beside Linux 6.6 |
| **seL4** | Formally verified microkernel (steep proof/framework curve) | Requires userland OS stack | GPLv2 / BSD | Clean-room C/ASM + **54/54 replayable QEMU gates** runnable in 60s via Docker, under **GPL-2.0-only / BSD-2-Clause** |

## Hardware Defense-in-Depth (`EL0 → EL1 → EL2`)

![ARM64 hardware defense-in-depth](https://www.eshine-os.org/assets/security-layers.v2.png)

## Replayable Verification & Codebase Footprint

![eshine-os 180/180 verification matrix and 25.7K LOC breakdown](https://www.eshine-os.org/assets/verification-matrix.v1.png)

*Figure shows the `180/180` historical baseline snapshot (`25.7K LOC`); `27.04-dev` mainline consolidated those 181 numbered gates into **54/54** numbered subsystem-named green gates (`<NN>.<subsystem>.<name>`, **0** quarantined, including `54.net.vm0_vm2_udp`) across **24.4K LOC**.*

## Quick Start

### Fast Boot (<60s after image build, zero Linux download)

```bash
# Option A: Pinned Docker / Podman (Ubuntu 24.04 + cross-gcc + QEMU 8.2.2)
git clone https://github.com/eshine-os/eshine-os.git && cd eshine-os
scripts/container.sh build && scripts/container.sh run-lite

# Option B: Native Linux (aarch64-linux-gnu-gcc, qemu-system-aarch64 8.2.x, python3)
make run-lite             # builds EL2 + VM0 RTOS + VM1 (~3s) and boots QEMU
make verify-fast          # build + smoke gates (host, EL2 MMU, VM0 boot)
```

### Full Dual-World (+ VM2 Linux 6.6)

```bash
# First run downloads & builds Linux 6.6 + musl + BusyBox inside the container
# (~5-15 min depending on network/CPU) and caches all artifacts in .work/.
scripts/container.sh run
# Native equivalent: make run
```

- `make verify` runs all **54** active subsystem-named green gates; `make verify-heavy` runs the **2** Yocto/Docker release gates; `scripts/bootstrap.sh --adopt` reuses offline `.work/` artifacts.

## 5-Minute Code Reading Map

Start with these nine files. The four core directories contain 24,383 lines across `.c`, `.h` and `.S` files, including comments and blank lines.

| File | LOC | What It Teaches |
|---|---:|---|
| [hypervisor/arch/arm64/start.S](hypervisor/arch/arm64/start.S) | 71 | EL2 boot entry & secondary CPU startup guard |
| [hypervisor/arch/arm64/mm/el2_mmu.c](hypervisor/arch/arm64/mm/el2_mmu.c) | 232 | 4-core EL2 Stage-1 L3 `W^X` (`RO+X` / `RW+XN`) MMU setup |
| [hypervisor/arch/arm64/mm/stage2.c](hypervisor/arch/arm64/mm/stage2.c) | 110 | Per-VM Stage-2 page tables (`SH=IS`, `AF=1`) & `tlbi ipas2e1is` revocation |
| [hypervisor/kernel/exceptions.c](hypervisor/kernel/exceptions.c) | 381 | EL2 synchronous trap decode, HVC dispatch & host IRQ handling |
| [hypervisor/kernel/vm.c](hypervisor/kernel/vm.c) | 1,259 | VM lifecycle state machine & fail-closed `xvmacl` table |
| [hypervisor/drivers/vgic.c](hypervisor/drivers/vgic.c) | 355 | Virtual GICv3 distributor/redistributor & LR injection |
| [rtos/rt_main.c](rtos/rt_main.c) | 295 | VM0 RTOS bring-up & device self-check chain |
| [rtos/rt_sched.c](rtos/rt_sched.c) | 482 | 2-vCPU SMP 32-priority bitmap scheduler & cross-CPU SGI wakeups |
| [rtos/rt_as.c](rtos/rt_as.c) | 823 | Per-process Stage-1 address spaces, ASID bitmap & `W^X` isolation |

## Honest Scope & Boundaries

| Area | Verified Today | Next Step |
|---|---|---|
| **Platform** | QEMU `virt` ARM64 (`-cpu cortex-a57 -smp 4`, QEMU 8.2.2) | Board HAL extraction → RPi 5 / RK3588 → automotive SoC + SMMU |
| **EL2 MMU & QEMU** | 4-core EL2 Stage-1 MMU (`M\|C\|I`, `A=0`, L3 `W^X`: `RO+X` / `RW+XN`) green on 8.2.2 | Validate EL2 MMU compatibility on QEMU 10.2+ |
| **Security Boundaries** | Stage-2 `SH=IS`/`tlbi`, `xvmacl`, `access_ok` + `.ex_table`, Stage-1 `W^X` (`RO+X` / `RW+XN`), dual-`PT_LOAD` ELFs | Boundary fuzzing, active `W^X` fault-injection gates & formal certification |
| **Verification** | **54 / 54** green active gates (**0** quarantined) + **2** heavy release gates | Expand real-silicon latency histograms & VM1 Android cockpit |

## Community & Contributing

Questions, architecture discussions, bug reports, and pull requests (English or 中文) are welcome:

- **Q&A & Architecture:** [GitHub Discussions](https://github.com/eshine-os/eshine-os/discussions)
- **Issues & `good first issue`:** [GitHub Issues](https://github.com/eshine-os/eshine-os/issues) · [Gitee Issues](https://gitee.com/eshine-os/eshine-os/issues)
- **PR Guide:** See [CONTRIBUTING.md](CONTRIBUTING.md) — external PRs only require standard DCO `Signed-off-by: Your Name <you@domain.com>` and passing `make verify-fast` (no `Model:` trailer required for human contributors).

## Repository, Releases & AI-Pair Discipline

- **Layout:** [hypervisor/](hypervisor/) (EL2 · 6,076 LOC) · [rtos/](rtos/) (VM0 · 16,799 LOC) · [guest/](guest/) (ABI & VM1 · 996 LOC) · [common/](common/) (shared log · 512 LOC) · [tools/verify/](tools/verify/) (QEMU gate suite) · [scripts/](scripts/) · [meta-eshine/](meta-eshine/) (Yocto).
- **AI-Pair Engineering:** Initiated by **Julian Chu**; built with cross-family T3 reviews (`Gemini 4 Neon` ↔ `Codex / GPT-6.2`) alongside `Claude Code`, `GLM-5.3`, and `DeepSeek V4.1` — where replayable QEMU gates judge truth and CI enforces real `Model:` attribution ([check-commit-msg.py](scripts/check-commit-msg.py), [ci.yml](.github/workflows/ci.yml)).
- **Releases & Mirrors:** `27.04-dev` mainline · **`v26.10`** (`2026-10-21`, [VERSION](VERSION)) · [GitHub](https://github.com/eshine-os/eshine-os) · [Gitee](https://gitee.com/eshine-os/eshine-os) · **GPL-2.0-only / BSD-2-Clause** ([LICENSE](LICENSE), [LICENSING.md](LICENSING.md), [NOTICE](NOTICE), [3rd/LEDGER.md](3rd/LEDGER.md); original project code in `v26.10` and `26.11-*` tags remains `Apache-2.0`).
