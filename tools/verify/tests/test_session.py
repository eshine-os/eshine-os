# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Exercise process ownership without starting QEMU."""

import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from gatesuite import session


class SessionTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.s = session.QemuSession([], tmp.name + "/sock", tmp.name + "/log")
        self.children = [Mock(pid=i) for i in (123, 456)]
        self.logs = []
        self.enterContext(patch.object(session.subprocess, "Popen",
                                       side_effect=self.children))
        self.kill = self.enterContext(patch.object(session.os, "killpg"))
        self.enterContext(patch.object(self.s, "_connect", self.connect))
        self.addCleanup(self.s.close)

    def connect(self, timeout):
        self.logs.append(self.s.log)
        Path(self.s.sock_path).touch()
        self.s.sock = Mock()

    def test_retry(self):
        self.s._wait_banner = Mock(side_effect=[(False, False), (True, True)])
        self.s.start(b"ready", retries=2, retry_sleep_s=0)
        self.assertTrue(self.logs[0].closed)
        self.assertFalse(self.logs[1].closed)
        self.s.close()
        self.s.close()
        self.assertTrue(self.logs[1].closed)
        self.assertFalse(Path(self.s.sock_path).exists())
        self.assertNotIn(self.s, session._LIVE)
        for proc in self.children:
            proc.wait.assert_called_once()

    def test_interrupt(self):
        self.s._wait_banner = Mock(side_effect=KeyboardInterrupt)
        with self.assertRaises(KeyboardInterrupt):
            self.s.start(b"ready")
        self.children[0].wait.assert_called_once()
        self.assertTrue(self.logs[0].closed)

    def test_keep(self):
        self.s._wait_banner = Mock(return_value=(True, True))
        self.s.start(b"ready")
        self.s.close(keep=True)
        self.assertNotIn(self.s, session._LIVE)
        self.assertTrue(Path(self.s.sock_path).exists())
        self.assertTrue(self.logs[0].closed)
        self.kill.assert_not_called()

    def test_split_serial_fields(self):
        self.s.sock = Mock()
        self.s.sock.recv.side_effect = [b"preempts: 1", b"23  ticks: 4", b"56\r", b"\n"]
        match = self.s.expect_regex(rb"preempts: (\d+)\s", 1, start=0)
        self.assertEqual(match.group(1), b"123")
        self.assertEqual(self.s.expect_line(b"ticks: ", 1, start=0), b"456")

    def test_deadline_and_buffer(self):
        self.s.sock = Mock()
        self.s.sock.recv.return_value = b"ready"
        self.s.recv()
        self.assertEqual(self.s.read_until(b"ready", 1, drain=False), 0)
        self.assertIsInstance(self.s.tail(), bytes)
        self.s.gate_deadline = 5
        with patch.object(session.time, "monotonic", return_value=6):
            with self.assertRaisesRegex(TimeoutError, "gate deadline"):
                self.s.read_until(b"other", 10)
