# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Command-line interface for the fixture-based gate suite."""

from __future__ import annotations

import argparse
import json
import os
import sys

from . import artifacts, registry, selection as selection_mod
from .runner import RunOptions, run, timeout_audit
from .session import install_signal_handlers
from .model import SUITES


def _parse_args(argv: list[str]) -> argparse.Namespace:
    p = argparse.ArgumentParser(
        description="fixture-based gate suite (independent QEMU fixtures)")
    p.add_argument("--suite", choices=SUITES, default="all",
                   help="8c4g | smoke | green | heavy | all (default all)")
    p.add_argument("--gates", help="gate IDs, numbers/ranges, or subsystems, e.g. 02.host.mmu,1-5,rtos.*,net")
    p.add_argument("--fixture", action="append", default=None,
                   help="only gates on this fixture (repeatable)")
    p.add_argument("--retries", type=int, default=1,
                   help="gate retries (passes on retry are reported FLAKY)")
    p.add_argument("--boot-retries", type=int, default=3,
                   help="QEMU zero-byte boot restarts (default 3)")
    p.add_argument("--jobs", type=int, default=1,
                   help="parallel workers (currently serial; reserved)")
    p.add_argument("--gate-cap", type=float, default=300.0,
                   help="per-gate wall-clock cap in seconds (default 300)")
    p.add_argument("--scenario-cap", type=float, default=1800.0,
                   help="per-scenario wall-clock cap in seconds (default 1800)")
    p.add_argument("--forensics", action="store_true",
                   help="print buffer tails on failures")
    p.add_argument("--keep-on-fail", action="store_true",
                   help="keep the failing QEMU alive for manual gdb")
    p.add_argument("--strict-artifacts", action="store_true",
                   help="label missing artifacts BLOCKED instead of SKIP (both fail)")
    p.add_argument("--list", action="store_true", help="list gates and exit")
    p.add_argument("--count", action="store_true",
                   help="print active/namespace/retired counts and exit")
    p.add_argument("--validate", action="store_true",
                   help="validate the registry and exit")
    p.add_argument("--timeouts", action="store_true",
                   help="print declared/effective timeout audit for the selected suite and exit")
    p.add_argument("--json", metavar="PATH", default=None,
                   help="write the result table as JSON (use - for stdout)")
    p.add_argument("--shard", metavar="K/N", default=None,
                   help="run every N-th scenario/batch/gate group (K=1..N)")
    p.add_argument("--include-retired", action="store_true",
                   help="include retired gates in --gates/--list")
    return p.parse_args(argv)


def _list(include_retired: bool) -> int:
    gates = registry.collect()
    retired = registry.RETIRED
    quarantined = selection_mod.load_quarantine()
    for gid, g in gates.items():
        if g.status == "retired" and not include_retired:
            continue
        fix = g.fixture or "static"
        if g.scenario:
            sc = registry.SCENARIOS.get(g.scenario)
            fix = "scenario:" + (sc.fixture if sc else "?")
        status = "quarantined" if gid in quarantined else g.status
        note = ("  # quarantined %s" % quarantined[gid].split()[0]
                if gid in quarantined else
                ("  # " + g.reason) if g.reason else "")
        print("[%-25s] %-10s %-18s %s%s"
              % (gid, status, fix, g.name, note))
    if include_retired:
        for gid, reason in sorted(retired.items()):
            print("[%-25s] retired    %s" % (gid, reason))
    return 0


def _count() -> int:
    gates = registry.collect()
    active = [g for g in gates.values() if g.status == "active"]
    green = selection_mod.select(suite="green").gates
    smoke = selection_mod.select(suite="smoke").gates
    heavy = selection_mod.select(suite="heavy").gates
    print("active=%d green=%d smoke=%d heavy=%d retired=%d total=%d"
          % (len(active), len(green), len(smoke), len(heavy),
             len(registry.RETIRED), len(gates)))
    return 0


def _validate() -> int:
    registry.collect()
    errors = registry.validate()
    if errors:
        for e in errors:
            print("invalid: " + e, file=sys.stderr)
        return 2
    print("registry: OK (%d active gates, %d retired, %d scenarios)"
          % (sum(1 for g in registry.GATE.values() if g.status == "active"),
             len(registry.RETIRED), len(registry.SCENARIOS)))
    return 0


def _timeouts(suite: str, gate_cap_s: float, scenario_cap_s: float) -> int:
    sel = selection_mod.select(suite=suite)
    opts = RunOptions(gate_cap_s=gate_cap_s, scenario_cap_s=scenario_cap_s)
    audit = timeout_audit(sel.gates, opts)
    max_g = audit["max_declared_gate"]
    max_desc = ("%s (%.0fs)" % max_g) if max_g else "none"
    print("timeouts: suite=%s gate_cap=%.0fs scenario_cap=%.0fs capped=%d "
          "(standalone=%d batched=%d) max_declared=%s"
          % (suite, audit["gate_cap_s"], audit["scenario_cap_s"],
             audit["capped_count"], audit["standalone_capped_count"],
             audit["batched_capped_count"], max_desc))
    print("scope: %s" % audit["scope"])
    for item in audit["capped_gates"]:
        print("  [%-25s] %-8s declared=%.0fs effective=%.0fs %s -> %s"
              % (item["gate_id"], item["mode"], item["declared_s"],
                 item["effective_s"], item["start_event"], item["end_event"]))
    for item in audit.get("uncapped_static_gates", ()):
        print("  [%-25s] %-8s declared=%.0fs effective=none %s -> %s (%s)"
              % (item["gate_id"], item["mode"], item["declared_s"],
                 item["start_event"], item["end_event"], item["actual_limit"]))
    return 0


def main(argv: list[str] | None = None) -> int:
    install_signal_handlers()
    args = _parse_args(sys.argv[1:] if argv is None else argv)
    if args.validate:
        return _validate()
    if args.count:
        return _count()
    if args.timeouts:
        return _timeouts(args.suite, args.gate_cap, args.scenario_cap)
    if args.list:
        return _list(args.include_retired)

    if args.jobs > 1:
        print("note: --jobs > 1 is reserved; running serially", file=sys.stderr)

    shard = None
    if args.shard:
        try:
            k_s, n_s = args.shard.split("/", 1)
            shard = (int(k_s), int(n_s))
        except ValueError:
            print("bad --shard %r (want K/N)" % args.shard, file=sys.stderr)
            return 2
        if shard[1] < 1 or not (1 <= shard[0] <= shard[1]):
            print("bad --shard %r (want 1 <= K <= N)" % args.shard,
                  file=sys.stderr)
            return 2

    sel = selection_mod.select(
        suite=args.suite, gates=args.gates, fixtures=args.fixture,
        include_retired=args.include_retired)
    if sel.unknown:
        print("unknown gate specs: %s" % ",".join(sel.unknown),
              file=sys.stderr)
        return 2
    if not sel.gates:
        print("no gates selected", file=sys.stderr)
        return 2
    print("verify: suite=%s gates=%d partial=%s"
          % (sel.suite, len(sel.gates), sel.partial))
    env = artifacts.load_env()
    if env.profile == "8c4g" and any("8c4g" not in g.suites for g in sel.gates):
        print("Use --suite 8c4g or unset ESHINE_PROFILE for mixed suites.", file=sys.stderr)
        return 2
    report = run(sel, env, RunOptions(
        retries=max(1, args.retries),
        boot_retries=max(1, args.boot_retries),
        shard=shard,
        forensics=args.forensics,
        keep_on_fail=args.keep_on_fail,
        strict_artifacts=args.strict_artifacts,
        jobs=max(1, args.jobs),
        gate_cap_s=args.gate_cap,
        scenario_cap_s=args.scenario_cap))
    if args.json:
        payload = {
            "suite": report.suite, "partial": report.partial,
            "started": report.started_utc,
            "duration_s": report.duration_s,
            "env": report.env,
            "counts": report.counts(),
            "coverage_error": report.coverage_error(),
            "timeouts": report.timeouts,
            "red": [r.gate_id for r in report.red()],
            "results": [r.as_dict() for r in report.results],
        }
        text = json.dumps(payload, indent=2)
        if args.json == "-":
            print(text)
        else:
            os.makedirs(os.path.dirname(os.path.abspath(args.json)),
                        exist_ok=True)
            with open(args.json, "w", encoding="utf-8") as fh:
                fh.write(text + "\n")
    return report.exit_code()