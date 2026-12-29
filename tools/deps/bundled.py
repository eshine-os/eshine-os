#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Read the flat manifest and verify bundled sources before extraction."""
import hashlib
import re
from pathlib import Path

import gzip
import io
import os
import sys
import tarfile
import tempfile

ROOT = Path(__file__).resolve().parents[2]

ZLIB_FILES = (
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


def prune(src_path, dst_path, files):
    with tarfile.open(src_path, "r:gz") as src_tf:
        members = {}
        for name in files:
            m = src_tf.getmember(name)
            data = src_tf.extractfile(m).read()
            members[name] = (m.mode, data)

    buf = io.BytesIO()
    with gzip.GzipFile(filename="", mode="wb", fileobj=buf, mtime=0) as gz:
        with tarfile.open(fileobj=gz, mode="w", format=tarfile.USTAR_FORMAT) as out_tf:
            dir_ti = tarfile.TarInfo(files[0].split("/")[0])
            dir_ti.type = tarfile.DIRTYPE
            dir_ti.mode = 0o755
            dir_ti.mtime = 0
            dir_ti.uid = 0
            dir_ti.gid = 0
            dir_ti.uname = ""
            dir_ti.gname = ""
            out_tf.addfile(dir_ti)
            for name in sorted(files):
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
    fd, tmp = tempfile.mkstemp(dir=dst_dir, prefix=".prune.")
    try:
        with os.fdopen(fd, "wb") as f:
            f.write(buf.getvalue())
        os.chmod(tmp, 0o644)
        os.replace(tmp, dst_path)
    except BaseException:
        try:
            os.unlink(tmp)
        except OSError:
            pass
        raise


def load_manifest(path):
    """Parse the flat component list supported by this manifest."""
    comps = []
    cur = None
    with open(path, encoding="utf-8") as f:
        for ln in f:
            s = ln.rstrip("\n")
            m = re.match(r"^  - name: (.+)$", s)
            if m:
                if cur:
                    comps.append(cur)
                cur = {"name": m.group(1).strip()}
                continue
            m = re.match(r"^    ([a-z0-9-]+): (.*)$", s)
            if m and cur is not None:
                if m.group(1) in cur:
                    raise ValueError("duplicate field: " + m.group(1))
                cur[m.group(1)] = m.group(2).strip()
    if cur:
        comps.append(cur)
    for field in ("name", "artifact", "external"):
        values = [c[field] for c in comps if field in c]
        if len(set(values)) != len(values):
            raise ValueError("duplicate " + field)
    return comps


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


CORE = {
    "zlib": ZLIB_FILES,
    "cjson": tuple("cJSON-1.7.18/" + f for f in ("LICENSE", "cJSON.c", "cJSON.h")),
}


def verified(c):
    path = Path(c["artifact"])
    if path.parent != Path("3rd") or not path.name.endswith(".tar.gz"):
        raise ValueError(f"invalid archive path: {path}")
    data = (ROOT / path).read_bytes()
    if hashlib.sha256(data).hexdigest() != c["sha256"]:
        raise ValueError(f"sha256 mismatch: {path}")
    return data


def inspect_archive(c, dest=None):
    name = c["name"]
    root = ("cJSON" if name == "cjson" else name) + "-" + c["version"]
    with tarfile.open(fileobj=io.BytesIO(verified(c)), mode="r:gz") as archive:
        files = set()
        seen = set()
        for m in archive:
            parts = m.name.split("/")
            if (parts[0] != root or any(p in ("", ".", "..") for p in parts)
                    or m.name in seen or not (m.isfile() or m.isdir())):
                raise ValueError(f"invalid member: {m.name}")
            seen.add(m.name)
            if m.isfile():
                files.add(m.name)
        if name in CORE:
            if files != set(CORE[name]) or seen != files | {root}:
                raise ValueError(f"unexpected core contents: {name}")
        elif name != "musl" or not all(root + "/" + f in files for f in
                                       ("configure", "Makefile", "COPYRIGHT")):
            raise ValueError(f"unsupported or incomplete archive: {name}")
        if dest:
            if any(Path(dest).iterdir()):
                raise ValueError("destination must be empty")
            archive.extractall(dest, filter="data")
            return Path(dest) / root

        def read(filename):
            return archive.extractfile(root + "/" + filename).read()

        if name != "musl":
            return {name + "-LICENSE.txt": read("LICENSE")}
        arm = b""
        for op in ("memcpy", "memset"):
            filename = f"src/string/aarch64/{op}.S"
            header, end, _ = read(filename).partition(b"*/")
            if not end or b"Arm Limited" not in header:
                raise ValueError("missing Arm notice")
            arm += f"=== {root}/{filename} ===\n".encode() + header + end + b"\n"
        return {"musl-COPYRIGHT.txt": read("COPYRIGHT"), "arm-musl-aarch64-MIT.txt": arm}


def ledger(comps):
    rows = ["| Component | Version | License | Location | Purpose |",
            "|---|---|---|---|---|"]
    for c in comps:
        rows.append("| " + " | ".join([c["name"], c["version"], c["license"],
                                       c.get("artifact", "external"), c["purpose"]]) + " |")
    return "\n".join(rows)


if __name__ == "__main__":
    import argparse
    parser = argparse.ArgumentParser()
    parser.add_argument("action", choices=["ledger", "extract", "prune"])
    parser.add_argument("args", nargs="*")
    opts = parser.parse_args()
    comps = load_manifest(ROOT / "3rd/manifest.yaml")
    if opts.action == "ledger":
        print(ledger(comps))
    else:
        name, *paths = opts.args
        component = next(c for c in comps if c["name"] == name and c["in-repo"] == "true")
        if opts.action == "extract":
            dest, = paths
            print(inspect_archive(component, dest))
        else:
            src, dst = paths
            if sha256_file(src) != component["upstream-sha256"]:
                parser.error("upstream sha256 mismatch")
            prune(src, dst, CORE[name])
