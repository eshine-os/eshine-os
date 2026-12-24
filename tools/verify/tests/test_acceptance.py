# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Exercise the runner and CI verdict with synthetic evidence, without QEMU."""

import io
import json
import os
import subprocess
import sys
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
from unittest.mock import Mock, patch

VERIFY = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(VERIFY))
import ci_report
from gatesuite import runner
from gatesuite.model import BLOCKED, FLAKY, PASS, SKIP, Gate, GateResult, RunReport
from gatesuite.selection import Selection, select


class AcceptanceTest(unittest.TestCase):
    env = SimpleNamespace(version="test", work=".", qemu="mock", banner=b"test",
                          log_dir=".", run_dir=".")

    def test_exact_coverage(self):
        for ids in ([], ["a"], ["a", "a"], ["a", "c"], ["a", "b", "b"]):
            rows = [GateResult(gid, gid, "test", PASS) for gid in ids]
            report = RunReport(rows, expected_ids=("a", "b"))
            self.assertTrue(report.coverage_error())
            self.assertEqual(report.exit_code(), 1)
        self.assertEqual(RunReport().exit_code(), 1)

    def test_retries_keep_first_failure(self):
        for mode in ("fresh", "scenario", "batch"):
            for boot in (True, False):
                with self.subTest(mode=mode, boot=boot):
                    check = Mock(side_effect=None if boot else [AssertionError("first"), None])
                    gate = Gate("g", "test", "fixture", lambda ctx: check(),
                                scenario="s" if mode == "scenario" else None,
                                batch="b" if mode == "batch" else None)
                    sc = SimpleNamespace(fixture="fixture", fn=lambda ctx: ctx.check(
                        "g", "test", check))
                    output = io.StringIO()
                    with patch.object(runner, "_missing_artifacts", return_value=[]), \
                         patch.object(runner.fixtures, "get"), \
                         patch.dict(runner.registry.SCENARIOS, s=sc), \
                         patch.object(runner, "QemuSession") as session, redirect_stdout(output):
                        if boot:
                            session.return_value.start.side_effect = [TimeoutError("first"), None]
                        report = runner.run(Selection("green", (gate,)), self.env,
                                            runner.RunOptions(retries=2, boot_retries=2))
                    row, = report.results
                    self.assertEqual((row.status, row.attempts), (FLAKY, 2))
                    self.assertIn("first", row.detail)
                    first_log = session.call_args_list[0].args[2]
                    self.assertIn(Path(first_log).name, row.detail)
                    self.assertNotEqual(row.log_path, first_log)
                    self.assertEqual(report.exit_code(), 1)
                    self.assertIn("RESULT FAIL gates=1 pass=0", output.getvalue())
                    self.assertNotIn("... PASS", output.getvalue())

    def test_exhaustion_preserves_both_errors(self):
        output = io.StringIO()
        budget = runner._Attempts(runner.RunOptions(retries=2))
        with redirect_stdout(output):
            self.assertTrue(budget.retry(AssertionError("initial"), "first.log"))
            last = AssertionError("final")
            self.assertFalse(budget.retry(last, "last.log"))
        self.assertIn("first.log AssertionError: initial", output.getvalue())
        self.assertIn("initial", budget.detail(last))
        self.assertIn("final", budget.detail(last))

    def test_scenario_omission_and_late_failure(self):
        gate = Gate("g", "test", "fixture", Mock(), scenario="s")

        def late(ctx):
            ctx.emit("g", "test")
            raise ValueError("late")

        for fn in (lambda ctx: None, late):
            sc = SimpleNamespace(fixture="fixture", fn=fn)
            with patch.object(runner, "_missing_artifacts", return_value=[]), \
                 patch.object(runner.fixtures, "get"), \
                 patch.dict(runner.registry.SCENARIOS, s=sc), \
                 patch.object(runner, "QemuSession"), redirect_stdout(io.StringIO()):
                report = runner.run(Selection("green", (gate,)), self.env)
            self.assertEqual(report.exit_code(), 1)

    def test_missing_artifacts_stay_on_owner(self):
        selection = select(suite="green")
        expected = list(ci_report.expected())
        self.assertEqual(set.union(*expected), {g.id for g in selection.gates})
        for strict in (True, False):
            for k, ids in enumerate(expected, 1):
                opts = runner.RunOptions(shard=(k, 3), strict_artifacts=strict)
                with patch.object(runner, "_missing_artifacts", return_value=["missing"]) as check, \
                     redirect_stdout(io.StringIO()):
                    report = runner.run(selection, self.env, opts)
                self.assertEqual({call.args[0].id for call in check.call_args_list}, ids)
                self.assertFalse(report.coverage_error())
                self.assertEqual(report.counts()[BLOCKED if strict else SKIP], len(ids))
                self.assertEqual(report.exit_code(), 1)


class MatrixTest(unittest.TestCase):
    def test_report_written_even_on_failure(self):
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "VERSION").write_text("1.0")
            paths = []
            for k, ids in enumerate(ci_report.expected(), 1):
                path = root / "evidence" / f"green-1-{k}" / "gates-summary.json"
                path.parent.mkdir(parents=True)
                report = RunReport([GateResult(g, g, "test", PASS) for g in ids])
                path.write_text(json.dumps(dict(suite="green", partial=False,
                                                counts=report.counts(),
                                                results=[r.as_dict() for r in report.results])))
                paths.append(path)
            path = paths[0]
            original = path.read_text()
            for case in ("pass", "flaky", "retry", "duplicate", "missing"):
                data = json.loads(original)
                rows = data["results"]
                if case == "flaky":
                    rows[0].update(status=FLAKY, attempts=2)
                    data["counts"][PASS] -= 1
                    data["counts"][FLAKY] += 1
                if case == "retry":
                    rows[0]["attempts"] = 2
                if case == "duplicate":
                    rows[0] = rows[1]
                path.write_text(json.dumps(data))
                if case == "missing":
                    path.unlink()
                output = root / case
                env = dict(os.environ, GITHUB_RUN_ATTEMPT="1", GITHUB_SHA="test",
                           GITHUB_RUN_ID="1", GITHUB_OUTPUT=str(output),
                           GITHUB_STEP_SUMMARY=str(root / "summary"))
                result = subprocess.run([sys.executable, str(VERIFY / "ci_report.py")],
                                        cwd=root, env=env, capture_output=True, text=True)
                self.assertEqual(result.returncode, int(case != "pass"), result.stderr)
                self.assertIn("name=green.v1-", output.read_text())
                report = json.loads((root / "verification.json").read_text())
                self.assertEqual(report["invalid_shards"],
                                 [] if case in ("pass", "flaky") else [1])
                self.assertEqual(report["counts"][FLAKY], int(case == "flaky"))
