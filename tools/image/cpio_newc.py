# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Shared deterministic SVR4 newc CPIO entry encoder."""


def pad4(n):
    return (-n) % 4


def pack_entry(name, data, *, mode=0o100644, ino=0, rmaj=0, rmin=0):
    """Encode a single newc entry with zeroed mtime/uid/gid/dev for determinism."""
    hdr_name = name.encode()
    vals = (
        ino,
        mode,
        0,           # uid: root
        0,           # gid: root
        1,           # nlink
        0,           # fixed mtime for reproducible archives
        len(data),
        0, 0,        # devmajor, devminor
        rmaj, rmin,
        len(hdr_name) + 1,
        0,           # unused checksum in newc
    )
    out = ("070701" + "".join("%08X" % v for v in vals)).encode()
    out += hdr_name + b"\x00"
    out += b"\x00" * pad4(len(out))
    out += data
    out += b"\x00" * pad4(len(data))
    return out


def trailer(*, mode=0, ino=0):
    return pack_entry("TRAILER!!!", b"", mode=mode, ino=ino)
