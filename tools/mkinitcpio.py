#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Build a fixed-size newc initramfs without root privileges."""
import argparse
import os
import stat
import sys


def _pad4(n):
    return (-n) % 4


def _entry(name, mode, size, rmaj, rmin, data):
    """Include the terminating NUL in the name length."""
    hdr_name = name.encode()
    head = ("070701" + "".join(
        "%08X" % v
        for v in (
            0,           # ino
            mode,
            0,           # uid:root
            0,           # gid:root
            1,           # nlink
            0,           # Fixed mtime for reproducible archives
            size,
            0, 0,        # devmajor, devminor
            rmaj, rmin,
            len(hdr_name) + 1,
            0,           # Unused checksum in newc
        )
    )).encode()
    out = head + hdr_name + b"\x00"
    out += b"\x00" * _pad4(len(out))
    out += data
    out += b"\x00" * _pad4(len(out))
    return out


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

    blob += _entry("TRAILER!!!", 0, 0, 0, 0, b"")

    if len(blob) > args.size:
        sys.exit("FAIL: cpio %d 字节 > 槽 %d" % (len(blob), args.size))
    blob += b"\x00" * (args.size - len(blob))
    sys.stdout.buffer.write(blob)


if __name__ == "__main__":
    main()
