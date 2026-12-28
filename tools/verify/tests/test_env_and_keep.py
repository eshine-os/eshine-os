# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Tests for dynamic env resolution and keep_on_fail in batch/scenario runs."""

from __future__ import annotations

import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from gatesuite import artifacts, registry, runner
from gatesuite.model import Gate, ScenarioFailure


class _FakeSession:
    def __init__(self, args, sock, log, name="fake"):
        self.args = args
        self.sock = sock
        self.log = log
        self.name = name
        self.buf = bytearray()
        self.gate_deadline = None
        self.closed_keep = []

    def start(self, banner, retries=1):
        pass

    def tail(self, n):
        return b""

    def close(self, keep=False):
        self.closed_keep.append(keep)


class _FakeFixture:
    def qemu_args(self, env, sock):
        return ["qemu", sock]

    def prepare(self, session, env):
        pass


class EnvAndKeepTests(unittest.TestCase):
    def test_load_env_resolves_overrides_dynamically(self):
        with tempfile.TemporaryDirectory() as td, \
                mock.patch.dict(os.environ, {}, clear=True):
            work = os.path.join(td, "custom-work")
            env = artifacts.load_env({"ESHINE_WORK": work})
            self.assertEqual(env.work, work)
            self.assertEqual(env.run_dir, os.path.join(work, "run"))
            self.assertEqual(env.log_dir, os.path.join(work, "logs"))
            self.assertTrue(os.path.isdir(env.run_dir))
            self.assertTrue(os.path.isdir(env.log_dir))

    def test_load_env_profile_selection(self):
        with tempfile.TemporaryDirectory() as td, \
                mock.patch.dict(os.environ, {}, clear=True):
            env = artifacts.load_env({"ESHINE_WORK": td, "ESHINE_PROFILE": "8c"})
            base = os.path.join(artifacts.REPO, "build", "qemu_virt", "8c")
            self.assertEqual(env.profile, "8c")
            self.assertEqual(env.elf, os.path.join(base, "eshine.elf"))
            self.assertEqual(env.rtos_bin, os.path.join(base, "rtos.bin"))
            self.assertEqual(env.guest2, os.path.join(base, "guest2.bin"))
            env12 = artifacts.load_env({"ESHINE_WORK": td, "ESHINE_PROFILE": "12c8g"})
            base12 = os.path.join(artifacts.REPO, "build", "qemu_virt", "12c8g")
            self.assertEqual(env12.profile, "12c8g")
            self.assertEqual(env12.elf, os.path.join(base12, "eshine.elf"))
            with self.assertRaises(ValueError):
                artifacts.load_env({"ESHINE_WORK": td, "ESHINE_PROFILE": "16c"})

    def test_batch_and_scenario_honor_keep_on_fail(self):
        with tempfile.TemporaryDirectory() as td:
            env = artifacts.load_env({"ESHINE_WORK": td})
            sessions = []

            def make_session(*args, **kwargs):
                s = _FakeSession(*args, **kwargs)
                sessions.append(s)
                return s

            def boom(_ctx):
                raise AssertionError("boom")

            g = Gate("99.test.fail", "fail", "fake", boom, batch="b1")
            opts = runner.RunOptions(retries=1, boot_retries=1, keep_on_fail=True)
            with mock.patch.object(runner, "QemuSession", side_effect=make_session), \
                 mock.patch.object(runner.fixtures, "get", return_value=_FakeFixture()):
                res = runner._run_batch("b1", [g], env, opts)
            self.assertEqual(res[0].status, "FAIL")
            self.assertEqual(sessions[-1].closed_keep, [True])

            def sc_fn(_ctx):
                raise ScenarioFailure("99.test.sc", "sc", AssertionError("sc boom"))

            sc = registry.ScenarioDef("sc1", "fake", ("99.test.sc",), sc_fn)
            g2 = Gate("99.test.sc", "sc", None, boom, scenario="sc1")
            with mock.patch.object(runner, "QemuSession", side_effect=make_session), \
                 mock.patch.object(runner.fixtures, "get", return_value=_FakeFixture()), \
                 mock.patch.dict(registry.SCENARIOS, {"sc1": sc}):
                res2 = runner._run_scenario("sc1", [g2], env, opts)
            self.assertEqual(res2[0].status, "FAIL")
            self.assertEqual(sessions[-1].closed_keep, [True])


if __name__ == "__main__":
    unittest.main()
