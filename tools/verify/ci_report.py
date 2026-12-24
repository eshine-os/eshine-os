# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Validate the green matrix and expose only public counters and gate IDs."""
import json
import os
import re
from collections import Counter
from pathlib import Path

from gatesuite.model import PASS, coverage_error
from gatesuite.runner import build_groups, group_gates, shard_groups
from gatesuite.selection import select

STATES = ("PASS", "FAIL", "SKIP", "BLOCKED", "FLAKY")


def expected():
    groups = build_groups(select(suite="green").gates)
    for index in range(1, 4):
        yield {g.id for g in group_gates(shard_groups(groups, index, 3))}


def collect(root, attempt):
    gates, missing = {}, []
    for index, ids in enumerate(expected(), 1):
        path = root / f"green-{attempt}-{index}" / "gates-summary.json"
        try:
            data = json.loads(path.read_text())
            rows = data["results"]
            if not isinstance(rows, list) or any(
                    type(row["attempts"]) is not int or row["attempts"] < 1
                    or (row["status"] == PASS and row["attempts"] != 1)
                    for row in rows):
                raise ValueError("invalid attempts")
            actual = {row["gate_id"]: row["status"] for row in rows}
            if (data["suite"] != "green" or data["partial"] is not False
                    or coverage_error(ids, (row["gate_id"] for row in rows))
                    or gates.keys() & ids or set(actual.values()) - set(STATES)
                    or data["counts"] != dict.fromkeys(STATES, 0) | dict(Counter(actual.values()))):
                raise ValueError("inconsistent evidence")
            gates.update(actual)
        except (OSError, KeyError, ValueError, TypeError) as error:
            print(f"Invalid shard {index}: {error}")
            missing.append(index)
    counts = Counter(gates.values())
    return {"suite": "green", "invalid_shards": missing,
            "counts": {key: counts[key] for key in STATES}, "gates": gates}


def main():
    attempt = os.environ["GITHUB_RUN_ATTEMPT"]
    report = collect(Path("evidence"), attempt)
    version = Path("VERSION").read_text().strip()
    if not re.fullmatch(r"[A-Za-z0-9._+-]{1,40}", version):
        raise ValueError("invalid VERSION")
    report.update(sha=os.environ["GITHUB_SHA"], run=os.environ["GITHUB_RUN_ID"],
                  attempt=attempt, version=version)
    Path("verification.json").write_text(json.dumps(report, indent=2) + "\n")
    # Public artifact metadata lets a read-only consumer avoid archive downloads.
    numbers = "-".join(str(report["counts"][key]) for key in STATES)
    state = "incomplete" if report["invalid_shards"] else "complete"
    with open(os.environ["GITHUB_OUTPUT"], "a") as out:
        print(f"name=green.v1-{attempt}-{state}-{numbers}-{version}", file=out)
    with open(os.environ["GITHUB_STEP_SUMMARY"], "a") as out:
        print(f"### Green · {state}\n", file=out)
        print(" · ".join(f"{k} {v}" for k, v in report["counts"].items()), file=out)
        for gid, status in sorted(report["gates"].items()):
            if status != "PASS":
                print(f"\n- {gid} · {status}", file=out)
    return int(bool(report["invalid_shards"]) or
               any(status != PASS for status in report["gates"].values()))


if __name__ == "__main__":
    raise SystemExit(main())
