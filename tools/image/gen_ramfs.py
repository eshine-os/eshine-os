#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Pack the ramfs tree as a newc archive with relative paths."""
import argparse
import os
import sys
from pathlib import Path

from allowlist import load_allowlist

from cpio_newc import pack_entry, trailer


def entry(name, data, ino):
    return pack_entry(name, data, mode=0o100644, ino=ino)


def main(src, dst, allowlist=None):
    blob = b""
    ino = 1
    if allowlist is not None:
        rels = load_allowlist(allowlist)
        for rel in rels:
            full = os.path.join(src, rel)
            if not Path(full).resolve().is_relative_to(Path(src).resolve()) or not os.path.isfile(full):
                sys.stderr.write(
                    "gen_ramfs: allowlist entry missing: %s\n" % rel
                )
                sys.exit(1)
            with open(full, "rb") as f:
                data = f.read()
            blob += entry(rel, data, ino)
            ino += 1
    else:
        # Keep a bootable recovery path when a development image lacks ash.
        busybox = os.environ.get("ESHINE_BUSYBOX")
        default = Path(src) / "bin/busybox"
        if busybox and Path(busybox).resolve() == default.resolve():
            busybox = None
        if busybox and not os.path.isfile(busybox):
            sys.exit("gen_ramfs: missing ESHINE_BUSYBOX: " + busybox)
        if not busybox and not default.exists():
            print("gen_ramfs: WARN /bin/busybox missing — VM0 will enter recovery; "
                  "run tools/deps/build-busybox.sh first")
        for root, dirs, files in os.walk(src):
            dirs.sort()
            override = busybox and os.path.relpath(root, src) == "bin"
            if override and "busybox" not in files:
                files.append("busybox")
            for fn in sorted(files):
                full = os.path.join(root, fn)
                rel = os.path.relpath(full, src).replace(os.sep, "/")
                if override and fn == "busybox":
                    full = busybox
                with open(full, "rb") as f:
                    data = f.read()
                blob += entry(rel, data, ino)
                ino += 1
    blob += trailer(mode=0o100644, ino=0)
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
