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
scripts/container.sh build      # Ubuntu 24.04 + cross-gcc + QEMU 8.2.2
scripts/container.sh run-lite   # Boot EL2 + VM0 RTOS + VM1 in seconds
```

To run the full dual-world setup (including VM2 Linux 6.6), run `scripts/container.sh run` (first run downloads and builds Linux 6.6 + BusyBox inside the container and caches them in `.work/`).

### Option B — Native Linux

Requires `aarch64-linux-gnu-gcc`, `qemu-system-aarch64` (8.2.x), `dtc`, and `python3`:

```bash
make run-lite         # Instant boot: EL2 + VM0 RTOS + VM1 (no Linux download)
make verify-fast      # Build + run smoke gates (1..18)
```

## Pull Request Guidelines

1. **Keep commits clean and verifiable:**
   - Subject line: `<subsystem>: concise summary` (ASCII, <= 72 bytes, no trailing period), e.g. `hypervisor: validate gdump length bound`.
   - Include a standard [DCO 1.1](https://developercertificate.org/) sign-off on the last line:
     ```text
     Signed-off-by: Your Name <you@domain.com>
     ```
   - Human contributors do **not** need a `Model:` trailer (CI runs `scripts/check-commit-msg.py --external-pr` on pull requests).
2. **SPDX & Clean-Room Licensing:**
<!-- REUSE-IgnoreStart -->
   - Every new file must follow the layered license policy in [LICENSING.md](LICENSING.md) with `SPDX-License-Identifier:` (`GPL-2.0-only` for `hypervisor/` & `rtos/`, `GPL-2.0-only OR BSD-2-Clause` for `common/` & `guest/*.h`, `BSD-2-Clause` for tools/scripts/examples) and `Copyright (c) <year> <author>`.
<!-- REUSE-IgnoreEnd -->
   - Cite only public hardware and protocol specifications (ARM ARM, GICv3, OASIS VirtIO, POSIX, Linux ABI).
3. **Host Independence & Verification:**
   - Keep external artifacts under `.work/` (`ESHINE_WORK`); never hardcode `/home/...` or `$HOME/...` paths in build/CI scripts.
   - Before opening a PR, run:
     ```bash
     scripts/check-host-independence.sh
     make verify-fast
     ```
     Include the verification output in your PR description.
