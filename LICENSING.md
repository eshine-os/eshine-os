<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 Julian Chu -->

# eshine-os Licensing & Privilege Boundaries

`eshine-os` follows the [REUSE 3.3 specification](https://reuse.software/spec-3.3/) so every file in this repository carries explicit, machine-readable copyright and SPDX licensing metadata (via file headers or `REUSE.toml`, with verbatim license texts under `LICENSES/`).

## 1. Layered License Map (`27.04-dev` and later)

<!-- REUSE-IgnoreStart -->
| Scope | SPDX License Identifier | Notes |
|---|---|---|
| `hypervisor/`, `rtos/`, `linker.ld`, `tools/dtb/*` | `GPL-2.0-only` | EL2 Type-1 Hypervisor, VM0 SMP RTOS kernel, kernel linker scripts, and embedded QEMU-derived DTBs |
| `common/`, `guest/*.h` (`fdt.h`, `gic.h`, `hvc.h`, `miniuart.h`, `timer.h`, `virtio.h`) | `GPL-2.0-only OR BSD-2-Clause` | Dual-licensed shared ABI headers and common log core (`common/`) for clean inclusion by both GPL-2.0-only kernels and BSD-2-Clause / proprietary userland or guests |
| `guest/main.c`, `guest/start.S`, `guest/vec.S`, `guest/linker.ld`, `scripts/`, `tools/`, `meta-eshine/`, `docker/`, documentation & CI configs | `BSD-2-Clause` | Bare-metal guest examples, EL0 userland demo sources, build/CI/verification tooling, Yocto metadata, and repository documentation |
| `tools/ramfs/bin/*` | `BSD-2-Clause AND MIT` (and `AND Zlib` for `ztest`) | Prebuilt static EL0 demo binaries linking `musl` (`MIT`), `cJSON` (`MIT`), or `zlib` (`Zlib`) |
| `3rd/*.tar.gz` & out-of-repo upstream guests | Upstream license (`MIT`, `Zlib`, `GPL-2.0`) | Tracked in `3rd/LEDGER.md` and `3rd/manifest.yaml`; large GPL guests (Linux 6.6, BusyBox 1.36.1) remain out-of-repo |
<!-- REUSE-IgnoreEnd -->

## 2. Privilege & Virtualization Isolation Boundaries

To provide legal clarity for automotive, industrial, and commercial adopters:

1. **Kernel Boundary (`EL2` & `EL1` VM0)**: `GPL-2.0-only` covers modifications and derivative works of the EL2 Hypervisor (`hypervisor/`), the VM0 RTOS kernel (`rtos/`), and the embedded DTBs (`tools/dtb/`).
2. **EL0 Userland & Independent Stage-2 Guests**:
   - Proprietary `EL0` userland applications running on `VM0` via standard system calls and the `BSD-2-Clause` side of the shared ABI headers (`common/`, `guest/*.h`) are independent user-space programs, not derivative works of the kernel.
   - Independent guest operating systems and workloads running in hardware Stage-2 isolated virtual machines (such as `VM1` or `VM2` Linux) communicating solely via standard `HVC` hypercalls and `virtio` interfaces are separate works and may be distributed under their own proprietary or open-source licenses.

## 3. Automotive Secure Boot Compatibility

<!-- REUSE-IgnoreStart -->
All GPL-licensed components owned by `eshine-os` are strictly locked to **`GPL-2.0-only`** (no "or later" clause, no GPLv3 upgrade path, and no GPLv3 Installation Information / anti-tivoization mandate). OEMs and Tier-1 suppliers may deploy `eshine-os` with hardware Secure Boot, firmware signing, and attestation frameworks aligned with UNECE R155 and ISO/SAE 21434 without license conflict.
<!-- REUSE-IgnoreEnd -->

## 4. Historical License Irrevocability

<!-- REUSE-IgnoreStart -->
All commits and release tags prior to the Path A re-licensing commit on the `27.04-dev` development line — including the frozen `v26.10` release tag and the `26.11-*` weekly development tags — were published under **`Apache-2.0`**, which is perpetual and irrevocable for those historical snapshots. The layered `GPL-2.0-only` / `BSD-2-Clause` license structure applies exclusively from the Path A re-licensing commit onward.
<!-- REUSE-IgnoreEnd -->

## 5. Third-Party Attribution (`NOTICE` & `3rd/LEDGER.md`)

Third-party components bundled in `3rd/` or integrated at build time are cataloged in `3rd/LEDGER.md` and `3rd/manifest.yaml`, and summarized in `NOTICE`. Repository compliance and SHA-256 pinning are verified by `tools/sbom-check.py` (gate `[179]`).
