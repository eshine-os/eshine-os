<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 Julian Chu -->
# VM0 POSIX subset deviations

All 58 candidate IDs are unrun. No waivers. Confirm source IDs against the
selected LTP revision before staging. Record missing sources or binaries as
errors. Thread attributes, TLS, locks, unnamed semaphores and signal sets
exercise guest libc as well as VM0. Existing thread creation and mutex demos
do not establish complete POSIX semantics. Timed waits need separate review
against VM0 timer resolution. Privileged clock changes and real-time scheduling
policy changes are outside this selection.

Append one row per non-pass with the JSONL evidence retained. Keep cases in
the manifest when they fail or are unsupported.

| Case | LTP revision | VM0 commit | Observed status | Reason / evidence | Follow-up |
|---|---|---|---|---|---|
