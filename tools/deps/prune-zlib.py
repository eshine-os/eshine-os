#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Deterministically prune upstream zlib-1.3.1.tar.gz to pure-Zlib core files.

Strips contrib/ (which includes GPL-2.0-or-later Ada bindings and BSL-1.0
DotZLib code) and other unused directories, keeping only the 24 pure-Zlib
core source, header, LICENSE, and README files needed by tools/deps/build-zlib.sh.

Usage:
  python3 tools/deps/prune-zlib.py <upstream-tar.gz> <output-core-tar.gz>
"""
import gzip
import io
import os
import sys
import tarfile
import tempfile

CORE_FILES = (
    "zlib-1.3.1/LICENSE",
    "zlib-1.3.1/README",
    "zlib-1.3.1/adler32.c",
    "zlib-1.3.1/compress.c",
    "zlib-1.3.1/crc32.c",
    "zlib-1.3.1/crc32.h",
    "zlib-1.3.1/deflate.c",
    "zlib-1.3.1/deflate.h",
    "zlib-1.3.1/gzguts.h",
    "zlib-1.3.1/infback.c",
    "zlib-1.3.1/inffast.c",
    "zlib-1.3.1/inffast.h",
    "zlib-1.3.1/inffixed.h",
    "zlib-1.3.1/inflate.c",
    "zlib-1.3.1/inflate.h",
    "zlib-1.3.1/inftrees.c",
    "zlib-1.3.1/inftrees.h",
    "zlib-1.3.1/trees.c",
    "zlib-1.3.1/trees.h",
    "zlib-1.3.1/uncompr.c",
    "zlib-1.3.1/zconf.h",
    "zlib-1.3.1/zlib.h",
    "zlib-1.3.1/zutil.c",
    "zlib-1.3.1/zutil.h",
)


def prune(src_path, dst_path):
    with tarfile.open(src_path, "r:gz") as src_tf:
        members = {}
        for name in CORE_FILES:
            m = src_tf.getmember(name)
            data = src_tf.extractfile(m).read()
            members[name] = (m.mode, data)

    buf = io.BytesIO()
    with gzip.GzipFile(filename="", mode="wb", fileobj=buf, mtime=0) as gz:
        with tarfile.open(fileobj=gz, mode="w", format=tarfile.USTAR_FORMAT) as out_tf:
            dir_ti = tarfile.TarInfo("zlib-1.3.1")
            dir_ti.type = tarfile.DIRTYPE
            dir_ti.mode = 0o755
            dir_ti.mtime = 0
            dir_ti.uid = 0
            dir_ti.gid = 0
            dir_ti.uname = ""
            dir_ti.gname = ""
            out_tf.addfile(dir_ti)
            for name in sorted(CORE_FILES):
                mode, data = members[name]
                ti = tarfile.TarInfo(name)
                ti.mode = 0o644 if (mode & 0o111) == 0 else 0o755
                ti.size = len(data)
                ti.mtime = 0
                ti.uid = 0
                ti.gid = 0
                ti.uname = ""
                ti.gname = ""
                out_tf.addfile(ti, io.BytesIO(data))

    dst_dir = os.path.dirname(os.path.abspath(dst_path))
    fd, tmp = tempfile.mkstemp(dir=dst_dir, prefix=".prune-zlib.")
    try:
        with os.fdopen(fd, "wb") as f:
            f.write(buf.getvalue())
        os.replace(tmp, dst_path)
    except BaseException:
        try:
            os.unlink(tmp)
        except OSError:
            pass
        raise


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.stderr.write("usage: prune-zlib.py <upstream.tar.gz> <core.tar.gz>\n")
        sys.exit(2)
    prune(sys.argv[1], sys.argv[2])
