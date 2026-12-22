# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Regression cases for independent gate and fixture budgets."""

import sys
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from gatesuite import runner
from gatesuite.model import BLOCKED, FAIL, FLAKY, Gate
from gatesuite.session import FloodError


class RetryTest(unittest.TestCase):
    def run_gate(self, mode, errors, boots, retries=1, start_error=None):
        env = SimpleNamespace(banner=b"ready", run_dir=".", log_dir=".")
        opts = runner.RunOptions(boot_retries=boots, retries=retries)
        check = Mock(side_effect=errors)
        gate = Gate("g", "test", "fixture", lambda ctx: check())
        sc = SimpleNamespace(fixture="fixture", fn=lambda ctx: ctx.check(
            gate.id, gate.name, check))
        with patch.object(runner.fixtures, "get"), \
             patch.dict(runner.registry.SCENARIOS, test=sc), \
             patch.object(runner, "QemuSession") as session:
            session.return_value.start.side_effect = start_error
            if mode == "fresh":
                result = runner._run_fresh(gate, env, opts)
            elif mode == "batch":
                result, = runner._run_batch("test", [gate], env, opts)
            else:
                result, = runner._run_scenario("test", [gate], env, opts)
            return result.status, result.attempts, check.call_count, session.call_count

    def test_budgets(self):
        for mode in ("fresh", "scenario", "batch"):
            with self.subTest(mode=mode):
                for boots in (1, 3):
                    self.assertEqual(self.run_gate(mode, [AssertionError(), None], boots),
                                     (FAIL, 1, 1, 1))
                self.assertEqual(self.run_gate(mode, [], 2, 4, TimeoutError()),
                                 (BLOCKED, 2, 0, 2))
                self.assertEqual(self.run_gate(mode, [FloodError(), AssertionError(), None],
                                               2, 2), (FLAKY, 3, 3, 3))
