<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 Julian Chu -->

# eshine-os Licensing & Privilege Boundaries

`eshine-os` follows the [REUSE 3.3 specification](https://reuse.software/spec-3.3/) so every file in this repository carries explicit, machine-readable copyright and SPDX licensing metadata (via file headers or `REUSE.toml`, with verbatim license texts under `LICENSES/`).

## 1. Layered License Map (`27.04-dev` and later)

<!-- REUSE-IgnoreStart -->
| Scope | SPDX License Identifier | Notes |
|---|---|---|
| `hypervisor/`, `rtos/`, `linker.ld`, `tools/dtb/*` | `GPL-2.0-only` | EL2 Type-1 Hypervisor, VM0 SMP RTOS kernel (including `rtos/user/rt_shell.c`), kernel linker scripts, and embedded QEMU-derived DTBs |
| `common/`, `guest/include/*.h` | `GPL-2.0-only OR BSD-2-Clause` | Dual-licensed shared ABI headers and common log core (`common/`) for inclusion by GPL-2.0-only kernels and BSD-2-Clause or independent userland/guests |
| `guest/vm1/main.c`, `guest/vm1/start.S`, `guest/vm1/vec.S`, `guest/vm1/linker.ld`, `userland/`, `scripts/`, `tools/`, `meta-eshine/`, `docker/`, documentation & CI configs | `BSD-2-Clause` | Bare-metal guest examples, EL0 userland demo sources, build/CI/verification tooling, Yocto metadata, and repository documentation |
| `tools/ramfs/bin/*` | `BSD-2-Clause AND MIT` (and `AND Zlib` for `ztest`) | Prebuilt static EL0 demo binaries linking `musl` (`MIT`, including `Arm Limited` 2012–2020 `aarch64` routines), `cJSON` (`MIT`), or `zlib` (`Zlib`); see `NOTICE` for GCC 13.3.0 Runtime (`GCC-exception-3.1`) conditions |
| `3rd/*.tar.gz`, `3rd/notices/*`, & out-of-repo upstream guests | Upstream license (see component table and package notices) | Tracked in `3rd/LEDGER.md` and `3rd/manifest.yaml`; cJSON and zlib are deterministically pruned to allowlisted files; large GPL guests (Linux 6.6, BusyBox 1.36.1) remain out-of-repo and excluded from release archives by default |
<!-- REUSE-IgnoreEnd -->

## 2. Privilege & Virtualization Isolation Boundaries

The statements below set out the project maintainer's licensing position and rely on genuine code independence rather than execution privilege level alone:

1. **Kernel & Built-in Shell (`EL2`, `EL1` VM0, `rtos/user/rt_shell.c`)**: `GPL-2.0-only` governs modifications and derivative works of `hypervisor/`, `rtos/`, `linker.ld`, and `tools/dtb/`. In particular, `rtos/user/rt_shell.c` is licensed under `GPL-2.0-only` even though its `.user` / `.user.data` sections execute at `EL0` (`rtos/linker.ld`).
2. **Embedded `ramfs.cpio` Archive**: `build/<board>/<profile>/ramfs.cpio` is assembled from independent `EL0` executables and configuration files (built in isolation for releases via `tools/ramfs-release.allowlist`) and embedded as an archive payload inside `rtos.bin` for `rtos/fs/rt_fsrv.c` to serve; embedding independent userland files in the archive does not by itself re-license those separate executables, provided the distribution satisfies all applicable licenses and corresponding-source obligations.
3. **Project Position on Independent `EL0` Applications & Stage-2 Guests**:
   - The project does **not** treat **independently developed** `EL0` userland programs as derivative works of the `GPL-2.0-only` kernel solely because they invoke the documented syscall boundary (`ES_NR_*` in `rtos/rtos.h` and `common/rt_tool_abi.h` and Linux-compatible syscall numbers) or include the `BSD-2-Clause` side of `common/` and `guest/include/*.h`.
   - The project does **not** treat **independently developed** guest operating systems or workloads running in Stage-2 virtual machines (`VM1`, `VM2`) as derivative works of `eshine-os` solely because they communicate over documented `HVC` hypercalls (`guest/include/hvc.h`) and `virtio` MMIO interfaces.
   - No blanket exemption is granted: works that copy, statically combine with, or create derivative modifications of `GPL-2.0-only` implementation code remain subject to `GPL-2.0-only` regardless of `EL0` or Stage-2 execution context.

## 3. GPL-2.0-only vs GPLv3 Installation Information & Automotive Compliance

<!-- REUSE-IgnoreStart -->
All GPL-licensed code owned by `eshine-os` is fixed at **`GPL-2.0-only`** (no "or later" upgrade clause). Compared to `GPL-3.0`, `GPL-2.0-only` does not impose GPLv3 Section 6 "Installation Information" obligations regarding authorization keys for user-modified software in consumer/embedded products. This license choice alone does **not** establish compliance with UNECE R155, ISO/SAE 21434, or any OEM Secure Boot requirement; product-level cybersecurity, regulatory, and legal clearance remain the integrator's responsibility.
<!-- REUSE-IgnoreEnd -->

## 4. Historical License Scope (`Apache-2.0`)

<!-- REUSE-IgnoreStart -->
Original project code in commits and release tags previously published with an `Apache-2.0` `LICENSE` (specifically `v26.10` and the `26.11-*` weekly development tags) remains permanently licensed under **`Apache-2.0`** for those historical snapshots, subject to all `Apache-2.0` terms (including patent-termination provisions) and the respective upstream licenses of any third-party components. Earlier pre-release development tags whose `README.md` stated `License: To be announced` (such as `26.08-1w` and `26.10-3w`) did not grant an `Apache-2.0` license. The layered `GPL-2.0-only` / `BSD-2-Clause` license structure applies from the Path A re-licensing commit onward.
<!-- REUSE-IgnoreEnd -->

## 5. Third-Party Attribution (`NOTICE` & `3rd/LEDGER.md`)

Third-party components bundled in `3rd/` or integrated at build time are cataloged in `3rd/LEDGER.md` and `3rd/manifest.yaml`, with verbatim upstream copyright texts archived under `3rd/notices/` and summarized in `NOTICE`. The CI static SBOM check (`tools/sbom-check.py`) enforces bidirectional matching between `3rd/*.tar.gz` and `3rd/manifest.yaml`, SHA-256 verification, in-repo GPL/BSL exclusion, `NOTICE` version and license coverage, generated ledger and external pin consistency, byte-exact upstream notices and core file allowlists, pinned SHA-256 digests for all four license texts, byte-exact `LICENSE` integrity against `LICENSES/GPL-2.0-only.txt`, and `REUSE.toml` coverage of tracked archives, notices, and ELFs.

The Yocto image gate compares the packaged `LICENSE`, four license texts and four upstream notices byte for byte with the repository copies.
