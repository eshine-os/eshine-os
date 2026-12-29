# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Guest error paths without a QEMU boot."""

from pathlib import Path
import subprocess
import tempfile
import unittest


class GuestTests(unittest.TestCase):
    def test_guest_contracts(self):
        root = Path(__file__).resolve().parents[3]
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "guest"
            subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                            "-Iguest/include", "tests/unit/guest.c", "-o", exe],
                           cwd=root, check=True)
            subprocess.run([exe], cwd=tmp, check=True)
