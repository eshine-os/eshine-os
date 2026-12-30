# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
from contextlib import redirect_stdout
import io
import json
from pathlib import Path
import sys
from types import SimpleNamespace
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import soak


class Pools(unittest.TestCase):
    def exercise(self, counts, boot=lambda _: "vm", error=None):
        now = 0
        out = io.StringIO()

        def work():
            nonlocal now
            now += 1

        def sample():
            return dict(boot=boot(now), used=dict(pages=counts[now]))

        args = SimpleNamespace(seconds=len(counts) - 1, interval=1)
        with patch.object(soak.time, "monotonic", lambda: now), redirect_stdout(out):
            if error:
                with self.assertRaisesRegex((ValueError, RuntimeError), error):
                    soak.run(args, sample, work)
            else:
                soak.run(args, sample, work)
        result = json.loads(out.getvalue().splitlines()[-1])
        self.assertEqual(result["result"], "FAIL" if error else "PASS")
        return result

    def test_summary(self):
        result = self.exercise([1, 2, 3, 1, 2])
        self.assertEqual(result["peaks"]["pages"], 3)
        self.assertEqual(result["delta"]["pages"], 1)
        self.assertEqual((result["rounds"], result["samples"]), (4, 5))

    def test_failures(self):
        self.exercise([1, 1, 2, 2, 3], error="monotonic")
        self.exercise([1, 1], boot=str, error="boot")
        self.exercise([True, 1], error="invalid")
        self.exercise([1, 1], error="insufficient")
