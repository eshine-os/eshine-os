#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Validate the fixed VM2 slot without extracting guest files on the host."""
import argparse
from pathlib import Path
import os
import stat
import sys

from cpio_newc import unpack

INIT = b"""#!/bin/sh
mount -t proc proc /proc
mount -t sysfs sysfs /sys
exec /bin/sh
"""

ROOT = Path(__file__).resolve().parents[2]
BASE = ("init", "bin/busybox", "bin/hello", "etc/motd")


def check(image, udp=False, fresh=False):
    if image.stat().st_size != 8 * 1024 * 1024:
        raise ValueError("initramfs must be exactly 8MiB (fixed-slot contract)")
    entries = unpack(image.read_bytes())
    for name in BASE + (("bin/udpdemo",) if udp else ()):
        if name not in entries:
            raise ValueError(f"missing or duplicate {name}")
        mode, data, _, _ = entries[name]
        if not stat.S_ISREG(mode) or not data or (name != "etc/motd" and not mode & 0o111):
            raise ValueError(f"invalid file or permissions: {name}")
        if name == "init":
            if data != INIT:
                raise ValueError("unexpected /init")
        elif fresh:
            source = ROOT / "tools/ramfs" / name
            if name == "bin/busybox":
                source = Path(os.environ.get("ESHINE_BUSYBOX", source))
            if data != source.read_bytes():
                raise ValueError(f"stale {name}")
    for name in ("bin/sh", "bin/mount"):
        mode, target, _, _ = entries.get(name, (0, None, 0, 0))
        if not stat.S_ISLNK(mode) or target != b"busybox":
            raise ValueError(f"invalid BusyBox link: {name}")
    for name, dev in {"console": (5, 1), "dev/null": (1, 3), "dev/mem": (1, 1)}.items():
        if name not in entries or not stat.S_ISCHR(entries[name][0]) or entries[name][2:] != dev:
            raise ValueError(f"invalid device: {name}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path, nargs="?")
    parser.add_argument("--emit-init", action="store_true")
    parser.add_argument("--udp", action="store_true")
    parser.add_argument("--fresh", action="store_true")
    args = parser.parse_args()
    if args.emit_init:
        sys.stdout.buffer.write(INIT)
    elif args.image:
        try:
            check(args.image, args.udp, args.fresh)
        except (OSError, ValueError) as exc:
            sys.exit(f"initramfs: {exc} (rebuild with scripts/bootstrap.sh --fetch)")
    else:
        parser.error("specify an image or --emit-init")
