#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Validate the fixed VM2 slot without extracting guest files on the host."""
import argparse
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
BASE = ("init", "bin/busybox", "bin/hello", "etc/motd")


def check(image, udp=False, fresh=False):
    if image.stat().st_size != 8 * 1024 * 1024:
        raise ValueError("initramfs must be exactly 8MiB (fixed-slot contract)")
    with image.open("rb") as archive:
        listing = subprocess.check_output(
            ["cpio", "-it", "--quiet"], stdin=archive, text=True).splitlines()
        listing = [name.removeprefix("./") for name in listing]
        required = BASE + (("bin/udpdemo",) if udp else ())
        for name in required:
            if listing.count(name) != 1:
                raise ValueError(f"missing or duplicate {name}")
            if fresh and name != "init":
                archive.seek(0)
                data = subprocess.check_output(
                    ["cpio", "-i", "--quiet", "--to-stdout", name], stdin=archive)
                if data != (ROOT / "tools/ramfs" / name).read_bytes():
                    raise ValueError(f"stale {name}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("--udp", action="store_true")
    parser.add_argument("--fresh", action="store_true")
    args = parser.parse_args()
    try:
        check(args.image, args.udp, args.fresh)
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        sys.exit(f"initramfs: {exc} (rebuild with scripts/bootstrap.sh --fetch)")
