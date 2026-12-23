# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Result lines and summary (streaming; one line per gate)."""

from __future__ import annotations

from .model import BLOCKED, FAIL, FLAKY, GateResult, RunReport


def print_result(r: GateResult) -> None:
    suffix = ""
    if r.attempts > 1:
        suffix += " attempts=%d" % r.attempts
    if r.scenario:
        suffix += " scenario=%s" % r.scenario
    print("  [%s] %s ... %s (%.1fs)%s"
          % (r.gate_id, r.name, r.status, r.duration_s, suffix), flush=True)
    if r.status == FLAKY and r.detail:
        print("      %s" % r.detail.splitlines()[0][:300], flush=True)
    elif r.status in (FAIL, BLOCKED) and r.detail:
        first = r.detail.splitlines()[0] if r.detail else ""
        print("      %s%s" % (first[:300],
                              ("  log=" + r.log_path) if r.log_path else ""),
              flush=True)


def print_summary(report: RunReport, *, allow_skip: bool = True) -> None:
    print(report.summary_line(allow_skip=allow_skip), flush=True)