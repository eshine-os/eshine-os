#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Build a fixed-size newc initramfs without root privileges."""
import argparse
import os
import sys

from cpio_newc import pack_entry, trailer


def _entry(name, mode, size, rmaj, rmin, data):
    del size
    return pack_entry(name, data, mode=mode, ino=0, rmaj=rmaj, rmin=rmin)


def _walk(root):
    """Emit parents before children in stable name order."""
    ents = []
    for base, dirs, files in os.walk(root):
        dirs.sort()
        files.sort()
        rel = os.path.relpath(base, root)
        if rel != ".":
            ents.append(("d", os.path.join(rel, "")))
        for f in files:
            ents.append(("f", os.path.join(rel, f)))
        for d in dirs:
            if os.path.islink(os.path.join(base, d)):
                ents.append(("l", os.path.join(rel, d + "/")))
    return ents


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("root", help="rootfs 目录")
    ap.add_argument("--size", type=int, required=True,
                    help="定长槽字节数(TRAILER 后零填充到此)")
    ap.add_argument("--dev", action="append", default=[],
                    help="设备节点 spec name:major:minor(如 console:5:1)")
    args = ap.parse_args()

    blob = b""
    for kind, rel in _walk(args.root):
        path = os.path.join(args.root, rel)
        name = rel.rstrip("/").replace(os.sep, "/")
        if kind == "d":
            blob += _entry(name, 0o040755, 0, 0, 0, b"")
        elif kind == "l" or os.path.islink(path):
            target = os.readlink(path).encode()
            blob += _entry(name, 0o120777, len(target), 0, 0, target)
        else:
            with open(path, "rb") as fh:
                data = fh.read()
            blob += _entry(name, 0o0100755, len(data), 0, 0, data)

    for spec in args.dev:
        name, major, minor = spec.split(":")
        blob += _entry(name, 0o020600, 0, int(major), int(minor), b"")

    blob += trailer(mode=0, ino=0)

    if len(blob) > args.size:
        sys.exit("FAIL: cpio %d 字节 > 槽 %d" % (len(blob), args.size))
    blob += b"\x00" * (args.size - len(blob))
    sys.stdout.buffer.write(blob)


if __name__ == "__main__":
    main()
