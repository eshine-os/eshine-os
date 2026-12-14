#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Pack the ramfs tree as a newc archive with relative paths."""
import argparse
import os
import sys


def field(v):
    return "%08X" % v


def entry(name, data, ino):
    vals = [ino, 0o100644, 0, 0, 1, 0, len(data), 0, 0, 0, 0,
            len(name) + 1, 0]
    out = b"070701" + "".join(field(v) for v in vals).encode()
    out += name.encode() + b"\0"
    out += b"\0" * ((4 - len(out) % 4) % 4)
    out += data
    out += b"\0" * ((4 - len(data) % 4) % 4)
    return out


def load_allowlist(path):
    items = []
    with open(path, encoding="utf-8") as f:
        for raw in f:
            line = raw.strip()
            if not line or line.startswith("#"):
                continue
            rel = os.path.normpath(line).replace(os.sep, "/")
            if rel.startswith("../") or os.path.isabs(rel):
                raise ValueError("invalid allowlist path: %s" % line)
            items.append(rel)
    if not items:
        raise ValueError("empty allowlist: %s" % path)
    return sorted(set(items))


def main(src, dst, allowlist=None):
    blob = b""
    ino = 1
    if allowlist is not None:
        rels = load_allowlist(allowlist)
        for rel in rels:
            full = os.path.join(src, rel)
            if not os.path.isfile(full):
                sys.stderr.write(
                    "gen_ramfs: allowlist entry missing: %s\n" % rel
                )
                sys.exit(1)
            with open(full, "rb") as f:
                data = f.read()
            blob += entry(rel, data, ino)
            ino += 1
    else:
        # BusyBox is optional for boot tests and is built outside the source
        # tree.
        if not os.path.exists(os.path.join(src, "bin", "busybox")):
            print("gen_ramfs: WARN /bin/busybox missing — bsh/run busybox "
                  "gates will fail; run tools/build-busybox.sh first")
        for root, dirs, files in os.walk(src):
            dirs.sort()
            for fn in sorted(files):
                full = os.path.join(root, fn)
                rel = os.path.relpath(full, src).replace(os.sep, "/")
                with open(full, "rb") as f:
                    data = f.read()
                blob += entry(rel, data, ino)
                ino += 1
    blob += entry("TRAILER!!!", b"", 0)
    with open(dst, "wb") as f:
        f.write(blob)
    print("gen_ramfs: %d bytes -> %s" % (len(blob), dst))


if __name__ == "__main__":
    ap = argparse.ArgumentParser(add_help=True)
    ap.add_argument("--allowlist", default=None,
                    help="pack only explicitly allowlisted relative paths")
    ap.add_argument("srcdir")
    ap.add_argument("dstfile")
    args = ap.parse_args()
    main(args.srcdir, args.dstfile, allowlist=args.allowlist)
