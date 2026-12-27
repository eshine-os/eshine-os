<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 Julian Chu -->
# Opt-in test drivers

Run from the repository root. Keep results under the worktree's ignored
`.work/`. Guest launchers are external fixture adapters. These drivers do
not install binaries or alter release images. Use exit zero only for verified
success. Send diagnostics to stderr.

## Host

`make host-test` compiles selected production definitions with a deterministic
clock and single-CPU lock stubs. `make host-cov` requires GCC and matching
gcov. The summary includes the harness and the selected lines only. No
scheduling, hardware isolation or locking guarantee follows from these tests.

## Benchmarks

`python3 tests/bench/run.py ipcbench ./samples --station 60 --environment virt`
runs the sample launcher with one argument, either `ipcbench`, `context-switch`
or `irq-latency`. Emit one integer microsecond duration per line for IPC round
trip, thread handoff or interrupt delivery respectively. Measure in the guest.
Output is a single JSON object following the wake-latency baseline with station,
UTC date, environment, demo, loops, max_us, avg_us and nonempty half-open
millisecond buckets. Aperiodic probes omit period_ms.

On a Python-equipped VM2 use the same command with `fio ./existing-file`
(existing readable 64 MiB or larger fixture) or `iperf3 SERVER` (dedicated
test peer) in place of the demo and launcher. Throughput replaces the latency
fields with bytes_per_second or bits_per_second respectively.

## POSIX

`python3 tests/ltp/run.py --list` checks the inventory. Cross-build the selected
open_posix_testsuite cases for VM0 and stage in a separate test image.
`python3 tests/ltp/run.py --case pthread_create/1-1 ./launch` passes the relative
ID to a launcher that resolves the staged executable and returns its PTS code.
Reserve 126/127 for launch/missing errors. Omit --case for closeout. Archive
JSONL stdout and update ltp/deviations.md. Any non-pass fails the run.

## Nightly

Run `bash .agents/bin/run-bounded.sh --qemu python3 tests/soak.py ./fixture`
with the outer command timeout disabled for the overnight job. The fixture
must keep one boot alive and support three simultaneous actions per round.

- `fork-exec` forks, execs a known program and checks the reaped status.
- `acl-grant-revoke-regrant` verifies shared access, denied access after
  revocation and restored access after re-grant.
- `udp-vm0-vm2` verifies a nonce round trip in both guests.
- `pools` emits a quiescent snapshot such as
  `{"boot":"run1","used":{"pages":42,"sockets":2}}`. Use current allocations,
  not lifetime peaks. Five consecutive samples with no decrease and net
  growth flag a possible leak. Warm up before starting. A changed boot or
  pool set invalidates the run. Each adapter call has a 120-second deadline.

For a separate opt-in smoke run, build the required artifacts and run
`tests/qemu-10.2.1.sh qemu-system-aarch64` with the desired executable.
The script checks the version before acquiring the shared QEMU lock.

## Three-domain experiments

Run from the repository root in the Linux build environment. These optional
experiments emit JSON lines to stdout and retain the UART stream under
`ESHINE_WORK`. Keep stdout alongside the serial log. Missing prerequisites
stop the run. Gates 59 and 72–74 are unchanged.

After the normal Linux bootstrap, run `make prepare-smoke && make prepare-8c4g`.

- `python3 tests/three_domain.py recovery` stops and rebuilds each VM in turn.
  It checks peer command execution before, during and after each outage,
  generation continuity, CPU bindings, RAM descriptors and Stage-2 pool
  reclamation. VM0.0 has 5 ticks per 100 ms frame. The five dedicated
  vCPUs report usage separately and must never throttle. Device checks
  cover the generated VM0/VM2 vnet assignment and empty runtime vPCI
  inventories. They do not cover physical passthrough.
- `python3 tests/three_domain.py rt` records the first 100 consecutive VM1
  FIFO50 wakeups without added load and again with two VM2 CPU workers.
  Each value is the actual monotonic wake time minus the absolute 10 ms
  schedule maintained by rt-period. After a full-period miss the probe
  reschedules from the actual wake time. Reports include nearest-rank P99,
  maximum, samples at least one period late and total periods missed.
  QEMU timings are descriptive and have no pass threshold.

For the built-in nightly adapter use `make prepare-smoke && make ESHINE_PROFILE=4c all`
and the Linux Image and UDP initramfs required by Gate 54. Run
`python3 tests/soak.py --qemu --seconds 28800 --interval 60`. The duration is
a requested runtime, not a measured stability result. The 4c VM1 demo
provides the shared-window fault probe absent from the full Linux guest.
One QEMU session warms up once, then runs VM0 background jobs and a VM2
server while the host drives VM1 revocation and recovery. Each round has
a 120-second deadline. Only VM1 may change generation, once per round.
Samples after job completion track current Stage-2 allocations globally
and by VM. Guest heap and socket usage are outside this adapter's scope.
