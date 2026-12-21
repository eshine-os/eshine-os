<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 Julian Chu -->

# Contributing to eshine-os

Thanks for checking out **eshine-os**! Questions, bug reports, architecture discussions, documentation fixes, and pull requests are all welcome.

## Where to Communicate

- **Questions & Architecture Discussions:** [GitHub Discussions](https://github.com/eshine-os/eshine-os/discussions)
- **Bug Reports, Ideas & `good first issue`:** [GitHub Issues](https://github.com/eshine-os/eshine-os/issues)
- **Mainland China Mirror Issues:** [Gitee Issues](https://gitee.com/eshine-os/eshine-os/issues)

## Quick Local Setup

### Option A — Pinned Container (Zero Host Toolchain Needed)

```bash
git clone https://github.com/eshine-os/eshine-os.git && cd eshine-os
scripts/container.sh build      # Ubuntu 24.04 + cross-gcc + QEMU 10.2.1
scripts/container.sh run-lite   # Boot EL2 + VM0 RTOS + VM1 in seconds
```

To run the full dual-world setup (including VM2 Linux 6.6), run `scripts/container.sh run` (first run downloads and builds Linux 6.6 + BusyBox inside the container and caches them in `.work/`).

### Option B — Native Linux

Requires `aarch64-linux-gnu-gcc`, `qemu-system-aarch64`, `dtc`, and `python3`.
The verification baseline is QEMU 10.2.1. To use a project-local build,
place the executable at `$ESHINE_WORK/qemu-10.2.1/bin/qemu-system-aarch64`
(default work directory `.work`). Native runs prefer this executable over
the one on `PATH`. An explicit `ESHINE_QEMU` takes precedence over both.

```bash
make run-lite         # Instant boot: EL2 + VM0 RTOS + VM1 (no Linux download)
make verify-fast      # Build + run smoke gates (host, EL2 MMU, VM0 boot)
```

## Pull Request Guidelines

1. **Keep commits clean and verifiable:**
   - Include a standard [DCO 1.1](https://developercertificate.org/) sign-off (use `git commit -s`):
     ```text
     Signed-off-by: Your Name <you@domain.com>
     ```
   - Recommended subject format: `<subsystem>: concise summary`, e.g. `hypervisor: validate gdump length bound`.
   - External contributors do **not** need `Model:` or `Review-Ref:` trailers (these are enforced on maintainer commits only; external PRs and merged contributor commits only require a valid `Signed-off-by:` DCO line).
2. **SPDX & Clean-Room Licensing:**
   - Every new file must follow the layered license policy in [LICENSING.md](LICENSING.md) with valid SPDX license and copyright headers (`GPL-2.0-only` for `hypervisor/` & `rtos/`, `GPL-2.0-only OR BSD-2-Clause` for `common/` & `guest/*.h`, `BSD-2-Clause` for tools/scripts/examples) and pass REUSE 3.3 lint.
   - Cite only public hardware and protocol specifications (ARM ARM, GICv3, OASIS VirtIO, POSIX, Linux ABI).
3. **Host Independence & Verification:**
   - Keep external artifacts under `.work/` (`ESHINE_WORK`); never hardcode `/home/...` or `$HOME/...` paths in build/CI scripts.
   - Before opening a PR, run:
     ```bash
     scripts/check-host-independence.sh
     make verify-fast
     ```
     Include the verification output in your PR description.
