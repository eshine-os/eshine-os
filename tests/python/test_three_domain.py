# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from three_domain import latency, recipes


class Domains(unittest.TestCase):
    def test_abort(self):
        fault = b"fault: ESR=0x90000006 FAR=0x41200001 HPFAR=0x412000"
        recipes.check_revocation(fault)
        for bad in (b"", fault + b"xvm: got", fault + b"xvm: acked",
                    fault.replace(b"06 ", b"07 "), fault.replace(b"9000", b"8000"),
                    fault.replace(b"001 ", b"fff1 "), fault[:-1] + b"1"):
            with self.assertRaises(AssertionError):
                recipes.check_revocation(bad)

    def test_latency(self):
        data = b"FIFO50 1\n1 0\n2 20000001\n"
        result = latency(data, 2)
        self.assertEqual((result["late_periods"], result["missed"]), (1, 2))
        with self.assertRaises(AssertionError):
            latency(data.replace(b"2 ", b"3 "), 2)
