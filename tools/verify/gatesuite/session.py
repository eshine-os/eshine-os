# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""QEMU session: spawn, serial socket, position-scoped reads, cleanup."""

from __future__ import annotations

import atexit
from contextlib import ExitStack, suppress
import os
import re
import signal
import socket
import subprocess
import time

_LIVE: set["QemuSession"] = set()


def install_signal_handlers() -> None:
    """Close live QEMU sessions on SIGINT/SIGTERM (no orphan QEMU)."""
    def handler(signum, _frame):
        for s in list(_LIVE):
            try:
                s.close()
            except OSError:
                pass
        raise SystemExit(128 + signum)

    signal.signal(signal.SIGINT, handler)
    signal.signal(signal.SIGTERM, handler)


class FloodError(RuntimeError):
    """The known all-space flood poisoned this boot; retry the fixture."""


class FixtureError(RuntimeError):
    """A fixture could not be established; retry with a fresh boot."""


@atexit.register
def _close_live() -> None:
    for s in list(_LIVE):
        try:
            s.close()
        except OSError:
            pass


class QemuSession:
    def __init__(self, args: list[str], sock_path: str, log_path: str,
                 name: str = "session"):
        self.args = args
        self.sock_path = sock_path
        self.log_path = log_path
        self.name = name
        self.proc: subprocess.Popen | None = None
        self.sock: socket.socket | None = None
        self.log = None
        self.buf = bytearray()
        self.epoch = 0
        self.gate_deadline: float | None = None
        self._resources = ExitStack()

    def _spawn(self) -> None:
        if os.path.exists(self.sock_path):
            os.unlink(self.sock_path)
        self._resources.callback(self._unlink)
        self.log = self._resources.enter_context(open(self.log_path, "ab"))
        self.log.write(b"\n==== %s %s ====\n"
                       % (self.name.encode(), time.strftime(
                           "%Y-%m-%dT%H:%M:%S").encode()))
        self.log.flush()
        self.proc = subprocess.Popen(
            self.args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
            start_new_session=True)
        self._resources.callback(self._stop)
        _LIVE.add(self)

    def _connect(self, timeout_s: float) -> None:
        deadline = time.monotonic() + timeout_s
        last_error: Exception | None = None
        while time.monotonic() < deadline:
            if os.path.exists(self.sock_path):
                s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                try:
                    s.connect(self.sock_path)
                except OSError as e:
                    last_error = e
                else:
                    self.sock = s
                    return
                finally:
                    if self.sock is not s:
                        s.close()
            time.sleep(0.05)
        raise TimeoutError("serial socket never appeared: %s (%r)"
                           % (self.sock_path, last_error))

    def start(self, banner: bytes, *, connect_timeout_s: float = 90.0,
              banner_timeout_s: float = 36.0, retries: int = 3,
              retry_sleep_s: float = 45.0) -> None:
        last_error: Exception | None = None
        for attempt in range(1, retries + 1):
            self.close()
            self._resources = ExitStack()
            self.buf = bytearray()
            self.epoch = 0
            self.gate_deadline = None
            with ExitStack() as attempt_cleanup:
                attempt_cleanup.callback(self.close)
                try:
                    self._spawn()
                    self._connect(connect_timeout_s)
                except OSError as e:
                    last_error = e
                else:
                    saw_bytes, ok = self._wait_banner(banner, banner_timeout_s)
                    if ok:
                        attempt_cleanup.pop_all()
                        return
                    if saw_bytes:
                        raise TimeoutError(
                            "boot banner absent in %.0fs; output so far:\n%s"
                            % (banner_timeout_s, self.buf.decode(errors="replace")))
                    last_error = TimeoutError(
                        "zero-byte boot (chardev family), attempt %d" % attempt)
            if attempt < retries:
                time.sleep(retry_sleep_s)
        raise TimeoutError("QEMU boot failed after %d attempts: %r"
                           % (retries, last_error))

    def _wait_banner(self, banner: bytes,
                     timeout_s: float) -> tuple[bool, bool]:
        deadline = time.monotonic() + timeout_s
        while time.monotonic() < deadline:
            if banner in self.buf:
                return True, True
            try:
                self.recv(timeout=0.3)
            except socket.timeout:
                continue
            except (ConnectionError, OSError):
                break
        return bool(self.buf), banner in self.buf

    def recv(self, timeout: float = 1.0) -> bytes:
        assert self.sock is not None
        self.sock.settimeout(timeout)
        chunk = self.sock.recv(4096)
        if not chunk:
            raise ConnectionError("guest closed the serial socket")
        self.buf += chunk
        if self.log is not None:
            self.log.write(chunk)
            self.log.flush()
        return chunk

    def read_until(self, needle: bytes | str | re.Pattern[bytes], timeout_s: float, *,
                   start: int | None = 0, drain: bool = True) -> int:
        needle = needle.encode() if isinstance(needle, str) else needle
        start = 0 if start is None else start
        deadline = time.monotonic() + timeout_s
        if self.gate_deadline is not None:
            deadline = min(deadline, self.gate_deadline)
        while True:
            if isinstance(needle, re.Pattern):
                if needle.search(self.buf, start):
                    break
            elif self.buf.find(needle, start) >= 0:
                break
            if time.monotonic() > deadline:
                if (self.gate_deadline is not None
                        and time.monotonic() > self.gate_deadline):
                    raise TimeoutError(
                        "gate deadline exceeded while waiting for %r"
                        % needle)
                raise TimeoutError(
                    "timeout waiting for %r; output so far:\n%s"
                    % (needle,
                       self.buf[start:][-4000:].decode(errors="replace")))
            try:
                self.recv(timeout=1.0)
            except socket.timeout:
                continue
        if drain:
            time.sleep(0.12)
            self.sock.settimeout(0.05)
            cap = time.monotonic() + 0.25
            try:
                while time.monotonic() < cap:
                    self.recv(timeout=0.05)
            except (socket.timeout, BlockingIOError):
                pass
        return start

    expect = read_until

    def expect_regex(self, pattern: bytes, timeout_s: float, *, start: int):
        regex = re.compile(pattern)
        self.read_until(regex, timeout_s, start=start, drain=False)
        return regex.search(self.buf, start)

    def expect_line(self, prefix: bytes, timeout_s: float, *, start: int):
        return self.expect_regex(re.escape(prefix) + rb"([^\r\n]*)\r*\n",
                                 timeout_s, start=start).group(1)

    def mark(self) -> int:
        return len(self.buf)

    def send(self, data: bytes | str) -> None:
        data = data.encode() if isinstance(data, str) else data
        self.epoch = len(self.buf)
        assert self.sock is not None
        self.sock.sendall(data)

    def send_guest(self, data: bytes | str) -> None:
        """Legacy 8-byte chunking (pl011 RX FIFO history)."""
        data = data.encode() if isinstance(data, str) else data
        self.epoch = len(self.buf)
        assert self.sock is not None
        for i in range(0, len(data), 8):
            self.sock.sendall(data[i:i + 8])
            time.sleep(0.05)

    def tail(self, n: int = 4000) -> bytes:
        return bytes(self.buf[-n:])

    def flooded(self, start: int = 0) -> bool:
        """Detect a stream of spaces on the console."""
        w = self.buf[start:]
        return (b"wvtrip: all-space chunk" in w
                or b" " * 512 in w)

    def _unlink(self) -> None:
        with suppress(FileNotFoundError):
            os.unlink(self.sock_path)

    def _stop(self) -> None:
        # start_new_session makes the child's PID its process group ID.
        with suppress(ProcessLookupError):
            os.killpg(self.proc.pid, signal.SIGTERM)
        try:
            self.proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            with suppress(ProcessLookupError):
                os.killpg(self.proc.pid, signal.SIGKILL)
            self.proc.wait(timeout=5)
        self.proc = None

    def close(self, keep: bool = False) -> None:
        _LIVE.discard(self)
        if self.sock is not None:
            with suppress(OSError):
                self.sock.close()
            self.sock = None
        if keep and self.proc is not None:
            # Hand off only the process and socket path, never the log fd.
            if self.log is not None:
                self.log.close()
            print("KEEP_SESSION: qemu pid=%s sock=%s log=%s"
                  % (self.proc.pid, self.sock_path, self.log_path))
        else:
            self._resources.close()
        self.log = None

    def __enter__(self) -> "QemuSession":
        return self

    def __exit__(self, exc_type, exc, tb) -> None:
        self.close(keep=False)
