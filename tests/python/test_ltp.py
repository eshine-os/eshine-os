# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
from contextlib import redirect_stdout, redirect_stderr
import io
import json
from pathlib import Path
import subprocess
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from ltp import run


class Posix(unittest.TestCase):
    def test_inventory(self):
        cases = [f"test/{i}-1" for i in range(50)]
        for bad in ("../1-1", "test/0-1", " test/1-2", "test/1-2 ", ""):
            with self.assertRaises(ValueError):
                run.manifest("\n".join(cases[:-1] + [bad]).encode())

    def test_launcher(self):
        for code, status in [(0, "PASS"), (1, "FAIL"), (2, "UNRESOLVED"),
                             (4, "UNSUPPORTED"), (5, "UNTESTED"), (126, "ERROR"),
                             (127, "ERROR"), (-9, "ERROR"), (None, "TIMEOUT")]:
            out, err = io.StringIO(), io.StringIO()
            with patch.object(sys, "argv", ["run", "--case", "pthread_create/1-1", "vm"]), \
                    patch.object(subprocess, "run") as launch, \
                    redirect_stdout(out), redirect_stderr(err):
                if code is None:
                    launch.side_effect = subprocess.TimeoutExpired("vm", 120, b"partial")
                else:
                    launch.return_value = subprocess.CompletedProcess([], code, "ok")
                self.assertEqual(run.main(), int(code != 0))
            row = json.loads(out.getvalue())
            self.assertEqual(row["status"], status)
            self.assertEqual(len(row["manifest_sha256"]), 64)
            self.assertEqual(json.loads(err.getvalue())["counts"], {status: 1})
