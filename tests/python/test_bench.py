# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from bench import run


class Bench(unittest.TestCase):
    def test_percentiles(self):
        data = run._collect_samples(lambda *_: "1000\n0\n999\n1001", "", "")
        self.assertEqual([data[k + "_us"] for k in ("min", "p50", "p95", "p99")],
                         [0, 999, 1001, 1001])
        self.assertEqual(data["buckets"], {"0-1ms": 2, "1-2ms": 2})
        for bad in ("", "-1", "1.5"):
            with self.assertRaises(ValueError):
                run._collect_samples(lambda *_: bad, "", "")

    def test_fio(self):
        size = 64 << 20
        read = dict(io_bytes=size, bw_bytes=99)
        job = dict(error=0, read=read)

        def fio(*args):
            self.assertIn("--readonly", args)
            self.assertIn("--allow_file_create=0", args)
            return json.dumps(dict(jobs=[job]))

        with tempfile.NamedTemporaryFile() as f:
            with self.assertRaises(ValueError):
                run._collect_fio(fio, f.name)
            f.truncate(size)
            self.assertEqual(run._collect_fio(fio, f.name)["bytes_per_second"], 99)
            read["io_bytes"] -= 1
            with self.assertRaises(ValueError):
                run._collect_fio(fio, f.name)

    def test_iperf(self):
        for value in (True, 0, -1, "1", float("nan"), float("inf")):
            payload = dict(end=dict(sum_received=dict(bits_per_second=value)))
            with self.assertRaises(ValueError):
                run._collect_iperf3(lambda *_: json.dumps(payload), "peer")
