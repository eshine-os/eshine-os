# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Result lines and summary (streaming; one line per gate)."""

from __future__ import annotations

from .model import BLOCKED, FAIL, FLAKY, SKIP, GateResult, RunReport


def print_result(r: GateResult) -> None:
    suffix = ""
    if r.attempts > 1:
        suffix += " attempts=%d" % r.attempts
    if r.sessions:
        suffix += " sessions=%d" % len(r.sessions)
    if r.timeout.get("timed_out"):
        eff = r.timeout.get("effective_s")
        eff_txt = "none" if eff is None else "%.0fs" % eff
        suffix += (" timeout=effective:%s/declared:%.0fs"
                   % (eff_txt, r.timeout["declared_s"]))
    if r.scenario:
        suffix += " scenario=%s" % r.scenario
    print("  [%s] %s ... %s (%.1fs)%s"
          % (r.gate_id, r.name, r.status, r.duration_s, suffix), flush=True)
    if r.status == FLAKY and r.detail:
        print("      %s" % r.detail.splitlines()[0][:300], flush=True)
    elif r.status in (FAIL, BLOCKED, SKIP) and r.detail:
        first = r.detail.splitlines()[0] if r.detail else ""
        print("      %s%s" % (first[:300],
                              ("  log=" + r.log_path) if r.log_path else ""),
              flush=True)


def print_summary(report: RunReport) -> None:
    error = report.coverage_error()
    if error:
        print("Invalid gate coverage: " + error, flush=True)
    print(report.summary_line(), flush=True)