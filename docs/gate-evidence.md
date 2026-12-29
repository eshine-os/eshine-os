<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 Julian Chu -->
# Gate Evidence, Timeout Semantics, and Quality Baseline

This document records the verification harness contracts and tool baselines for A5. Existing timeout caps, gate pass criteria, and CI definitions are preserved; changes to thresholds, warning enforcement, or new CI gates require separate approval.

## 1. BusyBox & Ramfs Preflight and VM0 Rescue Rejection

- **Artifact contract** (`tools/verify/gatesuite/artifacts.py`):
  - `Env.ramfs` defaults to `build/<board>/<profile>/ramfs.cpio` (overridable via `ESHINE_RAMFS`).
  - The `busybox` artifact check verifies four invariants using a pure-Python SVR4 `newc` CPIO reader (no external `cpio` dependency on macOS or Linux):
    1. `tools/ramfs/bin/busybox` exists and is non-empty (`make prepare-smoke`).
    2. `build/<board>/<profile>/ramfs.cpio` exists, is valid `newc` CPIO, and contains a non-empty `bin/busybox`.
    3. Embedded `bin/busybox` bytes match `tools/ramfs/bin/busybox` on disk.
    4. When `rtos.bin` exists, it embeds the current `build/<board>/<profile>/ramfs.cpio` bytes.
  - The `8c4g` artifact check additionally verifies that `build/qemu_virt/8c4g/rtos.bin` embeds its own required `build/qemu_virt/8c4g/ramfs.cpio`. Mixed suites use that same profile for the dual-Linux BusyBox check.
- **Fixture declarations** (`tools/verify/gatesuite/fixtures.py`):
  - `FullLinuxFixture` (`8c4g`), `VM0Fixture` (`vm0`), `VM0BootFixture` (`vm0boot`), `DualFixture` (`dual`), and `MultiFixture` (`multi`) declare `busybox` so missing or stale BusyBox/ramfs fails preflight as `BLOCKED` (under `--strict-artifacts`) or `SKIP` (otherwise), with exit code `1`.
  - `VM0ReadyFixture` (`vm0ready`) keeps `("elf",)` because it uses `attach=False`.
- **Runtime guard** (`tools/verify/gatesuite/recipes.py`):
  - When `attach_vm` attaches to VM0 expecting a non-rescue prompt (e.g. `ash> `), `_pump_until` rejects `rescue> ` immediately with `AssertionError`. A fallback rescue shell is never counted as `ash> ` passing.

## 2. Timeout Semantics & Declared/Effective Audit

Existing caps remain unchanged pending approval:

- `gate_cap_s = 300.0` (fresh, batch, static, and multi-session gates)
- `scenario_cap_s = 1800.0` (scenario fixtures)

**Exact scope**: `session.gate_deadline` is armed *after* fixture/session preparation (`after_fixture_prepare` / `after_session_prepare`) and enforced in `QemuSession.read_until` (`session_read_until`). A 300 s cap therefore does **not** bound fixture boot/prepare and does not guarantee whole-job termination at 300 s.

Inspect declared vs effective values for any suite with:

```bash
python3 tools/verify/gate_suite.py --timeouts --suite green
```

### Gates Declared Over 300 s (`green`: 12 = 7 standalone + 5 batched; `heavy`: 0 runner-capped)

| Gate ID | Suite | Mode | Declared | Cap | Effective |
|---|---|---|---|---|---|
| `31.user.ipc_mq_pipe_poll` | `green` | `batch` (`vm0-03`) | 520 s | 300 s | 300 s |
| `40.user.bsh` | `green` | `batch` (`vm0-04`) | 480 s | 300 s | 300 s |
| `41.user.part_cpu` | `green` | `fresh` | 1080 s | 300 s | 300 s |
| `42.user.part_mem` | `green` | `fresh` | 540 s | 300 s | 300 s |
| `46.obs.coredump` | `green` | `fresh` | 420 s | 300 s | 300 s |
| `49.obs.af_unix_sock` | `green` | `batch` (`vm0-04`) | 400 s | 300 s | 300 s |
| `50.obs.third_party` | `green` | `batch` (`vm0-04`) | 400 s | 300 s | 300 s |
| `51.obs.cyclictest` | `green` | `batch` (`vm0-04`) | 400 s | 300 s | 300 s |
| `52.vm2.linux_boot` | `green` | `fresh` | 480 s | 300 s | 300 s |
| `53.vm2.multi_world` | `green` | `fresh` | 450 s | 300 s | 300 s |
| `57.host.smc_trap_deny` | `green` | `fresh` | 480 s | 300 s | 300 s |
| `70.host.virtio_rng_console` | `green` | `fresh` | 360 s | 300 s | 300 s |

### Static Gates With No Unified Runner Cap

`runner.py` invokes `fixture=None` static gates directly without enforcing a unified 300 s deadline. Their real execution limits are per-phase internal timeouts; `timeout_info` reports `cap_s=None`, `effective_s=None`, `capped=False`, `enforced_by_runner=False`, and `end_event="no_unified_gate_cap"`.

| Gate ID | Suite | Declared | Effective | Start -> End Event | Actual Limit |
|---|---|---|---|---|---|
| `55.heavy.yocto_image` | `heavy` | 1800 s | none | `per_phase_internal` -> `no_unified_gate_cap` | build subprocess `1800 s` + independent boot session (`connect 90 s`, `banner 30 s`, step expects `<=60 s`) |
| `56.heavy.release_scripts` | `heavy` | 120 s | none | `per_phase_internal` -> `no_unified_gate_cap` | Shell syntax and toolchain runtime checks, `30 s` per subprocess |
| `72.linux.full_userland` | `green` / `8c4g` | 120 s | none | `per_phase_internal` -> `no_unified_gate_cap` | in-process image and manifest inspection |

Gates `64.linux.blk_persist` and `65.linux.ext_net_isolation` explicitly declare `timeout_mode="multi_session"` so their child sessions share the post-prepare 300 s runner cap (`after_session_prepare` -> `session_read_until`).

Every `GateResult` records `timeout` (`declared_s`, `cap_s`, `effective_s`, `capped`, `enforced_by_runner`, `actual_limit`, `start_event`, `end_event`, `timed_out`), and `RunReport` JSON includes a top-level `timeouts` summary with both `capped_gates` and `uncapped_static_gates`.

## 3. Multi-Session Gate Evidence (64, 65)

- `64.linux.blk_persist` (`blk-write`, `blk-read`) and `65.linux.ext_net_isolation` (`ext-net`) open QEMU sessions through `GateContext.child_session` (`tools/verify/gatesuite/model.py`, `tools/verify/gatesuite/gates/vm2_io.py`).
- Each child session gets a correlated name/socket/log path (`g-<gate>-a<attempt>-s<idx>-<phase>-<pid>`), records its phase/status/duration/error in `GateResult.sessions`, and shares the gate's remaining post-prepare timeout budget (`after_session_prepare` → `session_read_until`).
- Gate 64's planned second cold boot (`blk-read`) runs within `attempts=1` and is never counted as a retry.
- `_run_static` preserves first-failure details and log paths on retries; passing after retry is reported `FLAKY` (exit code `1`).

## 4. Compiler Warning & Stack-Frame Baseline

Measured in the pinned container `eshine-build:27.04-dev` (`aarch64-linux-gnu-gcc 13.3.0`, `gcc 13.3.0`, `GNU Make 4.3`, `Python 3.12.3`) on `4c` build at `9907b84` with `-Wall -Wextra -fstack-usage`:

- **Compiler warnings (`-Wall -Wextra`)**: `0`
- **Dynamic/unbounded stack frames (`-fstack-usage`)**: `0` (all emitted frames are `static`)

### Top EL2 Stack Frames (`hypervisor/`, `common/`)

| Function | Location | Frame Size |
|---|---|---|
| `virtio_con_dump` | `hypervisor/drivers/virtio/virtio_con.c:511` | 736 B |
| `eshine_log_vemit` | `common/eshine_log_core.c:342` | 624 B |
| `eshine_log_panic` | `common/eshine_log_core.c:429` | 432 B |
| `virtio_ext_selftest` | `hypervisor/drivers/virtio/virtio_vsock.c:622` | 416 B |
| `vm_info_dump` | `hypervisor/kernel/vm/vm.c:246` | 288 B |
| `shell_run` | `hypervisor/kernel/shell.c:818` | 288 B |
| `virtio_mmio_write` | `hypervisor/drivers/virtio/virtio.c:219` | 288 B |
| `vgic_vcpu_inject_lr` | `hypervisor/drivers/irqchip/gicv3.c:532` | 288 B |
| `vgic_vcpu_drain_locked` | `hypervisor/drivers/irqchip/gicv3.c:442` | 272 B |

### Top RTOS Stack Frames (`rtos/`)

| Function | Location | Frame Size |
|---|---|---|
| `sys_msg_send` | `rtos/syscall/sys_ipc.c:59` | 1168 B |
| `sys_msg_recv` | `rtos/syscall/sys_ipc.c:78` | 1120 B |
| `sys_msg_read` | `rtos/syscall/sys_ipc.c:162` | 1072 B |
| `rt_msg_long_server` | `rtos/ipc/rt_msg.c:962` | 672 B |
| `cmd_procdemo` | `rtos/user/ux_demos_posix.c:1282` | 624 B |
| `crash_core_dump` | `rtos/diag/rt_crash.c:289` | 592 B |
| `ux_exec` | `rtos/user/ux_elf.c:100` | 560 B |
| `sys_getrandom` | `rtos/syscall/sys_proc.c:433` | 560 B |
| `sys_writev` | `rtos/syscall/sys_fs.c:390` | 544 B |

## 5. Host Compatibility Issues (macOS)

Tracked separately from target firmware defects:

- **GNU Make 3.81 (`/usr/bin/make`)**: fails parsing at `Makefile:395: *** multiple target patterns. Stop.` because the `Makefile` uses GNU Make 3.82+ `private` target-specific variables (lines 116, 336, 395–398). Workaround: run builds inside `scripts/container.sh make ...` or install GNU Make >= 3.82.
- **Apple Clang 21.0.0 (`cc`)**: fails `make host-test` at `hypervisor/kernel/include/types.h:11:9` with `'NULL' macro redefined [-Werror,-Wmacro-redefined]` against macOS SDK `<sys/_types/_null.h>` (`__DARWIN_NULL`). Workaround: run `scripts/container.sh make host-test` (GCC 13.3.0).

## 6. Host-Test Scope & Static/Runtime Analysis Rollout Plan

`make host-test` compiles only `tests/unit/main.c`, `common/eshine_log_core.c`, and `hypervisor/arch/arm64/mm/stage2.c` plus included policy headers (14/14 PASS in `eshine-build:27.04-dev`: `log_ring`, `log_filter`, `log_format`, `log_ratelimit`, `stage2`, `exc_policy`, `vgic_ctx`, `psci_lifecycle`, `resource_policy_contract`, `virtio_latency_contract`, `frt`, `hrtimer`, `chacha`, `cpio`). Results cover only executed host paths—not EL2/RTOS runtime, MMU/GIC hardware, or SMP concurrency.

The following checks are deferred for separate approval (no package installs, forced `-Werror`, or new CI gates are added in A5):

| Check / Tool | Applicable Modules | False-Positive Handling | Cost & Rollout Gate |
|---|---|---|---|
| `gcc -fstack-usage` / `-Wframe-larger-than` | `hypervisor/`, `common/`, `rtos/` | Track explicit allowlist for diagnostic dumpers (`virtio_con_dump`, `sys_msg_*`) | Low (compile-time flag); ratify byte budget before gating |
| `gcc -fanalyzer` | `common/`, `tests/unit/`, selected `rtos/` | Suppress freestanding/MMIO pointer provenance false positives inline | Medium (build time); start report-only on `common/` |
| `cppcheck` / `clang-tidy` | `common/`, `hypervisor/`, `rtos/` | Exclude generated files, pin config and suppression list | Medium (new tool install); requires maintainer approval |
| Host ASan / UBSan | `make host-test` target only | Separate sanitizer build dir; exclude intentional UB probes | Low–medium (runtime overhead); optional local/CI lane |
| Python `unittest` + `syntax.sh` | `tools/verify/`, `scripts/` | Already active in CI `static` job | Low; keep mandatory |
