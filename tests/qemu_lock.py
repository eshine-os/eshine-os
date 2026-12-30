# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Serialize manual fixtures with the bounded gate runner."""
from contextlib import contextmanager
import fcntl
import os
from pathlib import Path
import subprocess
import sys


@contextmanager
def qemu_lock(run_dir):
    try:
        common = subprocess.check_output(
            ["git", "rev-parse", "--path-format=absolute", "--git-common-dir"],
            cwd=Path(__file__).resolve().parents[1], stderr=subprocess.DEVNULL, text=True)
        directory = Path(common.strip())
    except (FileNotFoundError, subprocess.CalledProcessError):
        directory = Path(run_dir)
    directory.mkdir(parents=True, exist_ok=True)
    path = directory / "eshine-qemu.lock"
    # The bounded runner already holds fd 9 across exec.
    try:
        inherited = os.path.samestat(os.fstat(9), path.stat())
    except OSError:
        inherited = False
    if inherited:
        fcntl.flock(9, fcntl.LOCK_EX)
        yield
    else:
        with path.open("a") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            yield


if __name__ == "__main__":
    with qemu_lock(sys.argv[1]):
        raise SystemExit(subprocess.call(sys.argv[2:]))
