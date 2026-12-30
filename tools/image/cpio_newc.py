# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Shared deterministic SVR4 newc CPIO codec."""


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


def unpack(raw):
    """Return canonical name -> (mode, data, major, minor) for one newc slot."""
    entries = {}
    off = 0
    while True:
        header = raw[off:off + 110]
        if len(header) != 110 or not header.startswith(b"070701"):
            raise ValueError(f"invalid or missing newc header at {off}")
        fields = header[6:]
        if fields.strip(b"0123456789abcdefABCDEF"):
            raise ValueError(f"invalid newc field at {off}")
        values = [int(fields[i:i + 8], 16) for i in range(0, 104, 8)]
        mode, size, namesize = values[1], values[6], values[11]
        start = off + 110
        end = start + namesize
        data = end + pad4(end)
        off = data + size + pad4(size)
        if namesize < 2 or off > len(raw) or raw[end - 1] or b"\0" in raw[start:end - 1]:
            raise ValueError("truncated or malformed newc entry")
        name = raw[start:end - 1].decode()
        if name == "TRAILER!!!":
            if size or raw[off:].strip(b"\0"):
                raise ValueError("invalid newc trailer or slot padding")
            return entries
        name = name.removeprefix("./").removesuffix("/")
        if any(part in ("", ".", "..") for part in name.split("/")) or name in entries:
            raise ValueError(f"invalid or duplicate newc member {name}")
        entries[name] = (mode, raw[data:data + size], values[9], values[10])
