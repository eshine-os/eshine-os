<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 Julian Chu -->
# RK3588 build, load and bench record

**Pending hardware evidence.** Copy this record per board and firmware
combination. A packaged build establishes no boot result. Use the
[bring-up guide](rk3588.md) for the board prerequisites and acceptance
criteria. Keep serial logs and board identifiers in local evidence storage.

## Build and retain the bundle

[macOS/Ubuntu · Bash] From the repository root with the project container
and dtc available, run one build and package the resulting 4c files.

```bash
scripts/container.sh make -j4 BOARD=rk3588 ESHINE_PROFILE=4c \
  --eval='bundle-rk: all ; scripts/release/package-rk3588.sh --pack' bundle-rk
```

- [ ] Record source commit, local changes, toolchain image ID, build log
  and exit code. Retain the printed bundle directory under the work root
  (container `/work`), including `load.txt` and `SHA256SUMS`.
- [ ] Archive `build/rk3588/resources/4c/{report.json,rk3588.args}`
  alongside the bundle. Record the report's config_id. Preserve the ELF
  for symbol resolution. Keep separate bundles for the diagnostic builds
  in stages 2 and 4 and record their source changes.
- [ ] For stage 6 append the container paths of the Linux 6.6 Image and
  initrd after `--pack` inside the quoted recipe. Record both input hashes.
  Use the packaged 8 MiB padded initrd. The base bundle omits both files.
- [ ] Before transfer, run `sha256sum -c SHA256SUMS` inside the selected
  bundle. Match the transferred files against the same manifest.

## Load checklist

- [ ] Obtain board access approval, the completed board-specific preflight,
  a known-good bundle ID and an approved recovery procedure before entry.
  Record board revision, ATF and U-Boot versions, UART2 baud and reset state.
- [ ] Reserve [0x40000000, 0x60000000). Record loader scratch and source
  ELF address ranges outside it. Confirm DMA quiescence and PSCI via SMC.
- [ ] Compare the actual ELF segment destinations and entry 0x40200000
  with the ELF program headers and load plan. Record affinity zero,
  non-secure EL2, MMU and data cache off, and completed payload clean.
- [ ] Record actual address and byte count per loaded payload. For VM0
  use rtos.bin at 0x50000000. For VM2 use Image at 0x58080000 and initrd
  at 0x5c000000. Leave guest2.bin unused unless separately required.
  Keep the host DTB out of guests and physical passthrough disabled.

## Stage log

Start each row from a fresh handoff. Attach a separate record to each row
with board and firmware IDs, build and manifest IDs, actual load state,
serial trace path, first error with timestamp or line number, and outcome.
On silence record the last loader observation. Stop at the first mismatch,
retain the failed evidence and use only the approved recovery procedure.
Record recovery outcome before another attempt.

| Stage | Evidence to attach | Record | Result |
|---|---|---|---|
| 1 Early UART | Pre-MMU polling marker with guests stopped | — | Pending |
| 2 EL2 Stage-1 | Live text, constants, data and UART permissions, diagnostic fault and symbolized caller | — | Pending |
| 3 Interrupts and time | CPU affinity to GICR mapping, per-CPU VTR and LR count, advancing ticks and timeout status | — | Pending |
| 4 VM0 single CPU | Diagnostic build ID, vCPU0-only scheduling trace, shell and timer progress | — | Pending |
| 5 VM0 SMP | Stock build ID, host and guest CPU_ON traces, work on both vCPUs and peer SGI acknowledgement | — | Pending |
| 6 VM2 Linux | 6.6 banner, two online CPUs, userspace console and virtual-only guest tree | — | Pending |

These records cover only the six checks in the guide. Three-domain operation,
physical latency and DMA passthrough require separate evidence.
