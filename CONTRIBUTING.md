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
scripts/container.sh run-lite   # Boot 4c fixture (EL2 + VM0 RTOS + bare-metal VM1, no Linux download)
```

To run the default `8c4g` dual-Linux setup (VM0 RTOS + VM1 `PREEMPT_RT` Linux 6.6 + VM2 Linux 6.6), run `scripts/container.sh run` (first run downloads and builds both Linux 6.6 kernels, musl, BusyBox, and initramfs images inside the container and caches them in `.work/`).

### Option B — Native Linux

Requires `aarch64-linux-gnu-gcc`, `qemu-system-aarch64`, `dtc`, and `python3`.
The verification baseline is QEMU 10.2.1. Native runs and verification use
`ESHINE_QEMU` when set, then look for `qemu-system-aarch64` on `PATH`.
If neither is available, they fall back to
`$ESHINE_WORK/qemu-10.2.1/bin/qemu-system-aarch64` (default work directory `.work`).

```bash
make ESHINE_PROFILE=4c run-lite  # Instant 4c boot: EL2 + VM0 RTOS + bare-metal VM1 (no Linux download)
make prepare-smoke               # Build VM0 BusyBox for gate 06 (ash prompt)
make verify-fast                 # Build + run 4c smoke gates (host, EL2 MMU, VM0 boot)
```

Default `make` / `make run` selects `ESHINE_PROFILE=8c4g` and requires the Linux images cached under `.work/linux/`. For Docker, `scripts/container.sh selftest` builds the toolchain image, prepares BusyBox with network access, then runs strict 4c smoke offline.

## Pull Request Guidelines

1. **Follow the Linux kernel commit template and DCO:**
   - Run `scripts/install-hooks.sh` once per clone to enable `.gitmessage` (`commit.template`) and the lightweight DCO hook (`.githooks/commit-msg`).
   - Subject: `<subsystem>: <concise imperative summary>` (conventionally <= 72 chars, no trailing period — guideline, not strictly policed).
   - Body: leave a blank line after the subject and explain *why* the change is needed, root cause or mechanism, and any trade-offs (wrap around 72 columns).
   - Optional standard Linux kernel trailers: `Fixes:`, `Link:`, `Closes:`, `Reported-by:`, `Suggested-by:`, `Tested-by:`, `Reviewed-by:`, `Acked-by:`, `Co-developed-by:`.
   - Required [DCO 1.1](https://developercertificate.org/) sign-off (use `git commit -s`):
     ```text
     Signed-off-by: Your Name <you@domain.com>
     ```
   - No AI attribution trailers (`Model:`, `Assisted-by:`) are required; hooks and CI enforce DCO `Signed-off-by:` and non-empty subjects only.
2. **SPDX & Clean-Room Licensing:**
   - Every new file must follow the layered license policy in [LICENSING.md](LICENSING.md) with valid SPDX license and copyright headers (`GPL-2.0-only` for `hypervisor/` & `rtos/`, `GPL-2.0-only OR BSD-2-Clause` for `common/` & `guest/include/*.h`, `BSD-2-Clause` for tools/scripts/examples) and pass REUSE 3.3 lint.
   - Cite only public hardware and protocol specifications (ARM ARM, GICv3, OASIS VirtIO, POSIX, Linux ABI).
3. **Host Independence & Verification:**
   - Keep external artifacts under `.work/` (`ESHINE_WORK`); never hardcode `/home/...` or `$HOME/...` paths in build/CI scripts.
   - **Update affected gates before merging every change.** Trace changes through CI workflows, scripts, assertions, fixtures and cache keys. Update affected checks in the same change without weakening acceptance criteria. Run the smallest affected CI checks on the final revision and report the results. If no gate needs updating, explain why. Do not merge with outdated or failing checks.
   - Before opening a PR, run:
     ```bash
     scripts/checks/check-host-independence.sh
     make prepare-smoke && make verify-fast
     ```
     Include the verification output in your PR description.
