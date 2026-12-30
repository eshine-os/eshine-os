#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Check component metadata, archive hashes and license notices."""
import fnmatch
import glob
import hashlib
import json
import os
import re
import sys
import tomllib
from pathlib import Path

from image.allowlist import load_allowlist
from deps.bundled import inspect_archive, ledger, load_manifest

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

LICENSE_SHA256 = {
    "LICENSES/BSD-2-Clause.txt": "017b5ee48f680e82cba79141c7895a1f02b856df2512225f5c427fe36765ef0b",
    "LICENSES/GPL-2.0-only.txt": "aaf135472f81c5b4a0dca9367e5bb5e9750032b5bebe5442b36e4c0a47430df3",
    "LICENSES/MIT.txt": "b05785f9f18e6716bab63424b11454513b9943a222595b70411009202fc592b5",
    "LICENSES/Zlib.txt": "bfb1112d49db5b1daecdfef24bd7e2f3ea0bafb33aa67aa0ab51e2bf8407c03d",
}

REQUIRED_FIELDS = ("name", "version", "license", "source", "in-repo", "purpose")
FORBIDDEN_INREPO_RE = re.compile(r"^(?:A?L?GPL|BSL)(?:-|$)", re.IGNORECASE)
FORBIDDEN_V3_RE = re.compile(r"^(?:A?L?GPL)-3\.0", re.IGNORECASE)


def license_tokens(expr):
    """Split the SPDX expression into license identifiers."""
    return [
        tok for tok in re.findall(r"[A-Za-z0-9.+-]+", expr)
        if tok not in ("AND", "OR", "WITH")
    ]


def validate_reuse_toml(toml_path, required_targets):
    """Check REUSE coverage for files without inline license headers."""
    try:
        with open(toml_path, "rb") as f:
            data = tomllib.load(f)
    except (OSError, tomllib.TOMLDecodeError) as exc:
        return "FAIL: REUSE.toml parse error: %s" % exc

    if data.get("version") != 1:
        return "FAIL: REUSE.toml missing version = 1"

    anns = data.get("annotations")
    if not isinstance(anns, list) or not anns:
        return "FAIL: REUSE.toml has no annotations"

    patterns = []
    for idx, ann in enumerate(anns):
        paths = ann.get("path")
        lic = ann.get("SPDX-License-Identifier")
        cpr = ann.get("SPDX-FileCopyrightText")
        if not paths or not lic or not cpr:
            return "FAIL: REUSE.toml annotation[%d] incomplete" % idx
        if isinstance(paths, str):
            paths = [paths]
        if not isinstance(paths, list) or not all(isinstance(p, str) and p for p in paths):
            return "FAIL: REUSE.toml annotation[%d] invalid path" % idx
        for tok in license_tokens(str(lic)):
            if FORBIDDEN_V3_RE.match(tok):
                return "FAIL: REUSE.toml contains forbidden GPLv3 family: %s" % lic
        patterns.extend(paths)

    for target in required_targets:
        if not any(fnmatch.fnmatch(target, pat) for pat in patterns):
            return "FAIL: REUSE.toml does not cover %s" % target
    return None


def main():
    mpath = os.path.join(REPO, "3rd/manifest.yaml")
    comps = load_manifest(mpath)
    if not comps:
        print("FAIL: manifest.yaml parsed empty")
        return 1

    for field in ("name", "external", "artifact"):
        values = [c[field] for c in comps if field in c]
        if len(values) != len(set(values)):
            raise ValueError("duplicate component " + field)
    inrepo_artifacts = set()
    for c in comps:
        for f in REQUIRED_FIELDS:
            if f not in c or not c[f]:
                print("FAIL: component %r missing field %r" % (c.get("name"), f))
                return 1
        toks = license_tokens(c["license"])
        if not toks:
            print("FAIL: empty license expression for %s" % c["name"])
            return 1
        if c["in-repo"] == "true":
            if "artifact" not in c:
                print("FAIL: in-repo component missing artifact: %s" % c["name"])
                return 1
            art_rel = c["artifact"]
            art = os.path.join(REPO, art_rel)
            if not os.path.isfile(art):
                print("FAIL: in-repo artifact missing: %s" % art_rel)
                return 1
            if c["version"] not in os.path.basename(art):
                print("FAIL: version pin broken: %s vs %s"
                      % (c["version"], art_rel))
                return 1
            if "sha256" not in c:
                print("FAIL: in-repo artifact missing sha256 pin: %s" % c["name"])
                return 1
            for filename, expected in inspect_archive(c).items():
                if Path(REPO, "3rd/notices", filename).read_bytes() != expected:
                    raise ValueError("upstream notice mismatch: " + filename)
            for tok in toks:
                if FORBIDDEN_INREPO_RE.match(tok):
                    print("FAIL: forbidden in-repo license token %r on %s"
                          % (tok, c["name"]))
                    return 1
            inrepo_artifacts.add(art_rel)
        elif c["in-repo"] != "false":
            print("FAIL: invalid in-repo value %r on %s" % (c["in-repo"], c["name"]))
            return 1

    # Reject unlisted archives as well as missing files.
    disk_tarballs = sorted(
        os.path.relpath(p, REPO).replace(os.sep, "/")
        for p in glob.glob(os.path.join(REPO, "3rd", "*.tar.gz"))
    )
    untracked_tar = [p for p in disk_tarballs if p not in inrepo_artifacts]
    if untracked_tar:
        print("FAIL: 3rd tarball not registered in manifest.yaml: %s"
              % ", ".join(untracked_tar))
        return 1

    external = {c["external"]: c for c in comps if "external" in c}
    pins = json.loads(Path(REPO, "tools/artifacts.json").read_text())
    pins.pop("_comment", None)
    if set(external) != set(pins):
        raise ValueError("external artifact coverage mismatch")
    for key, pin in pins.items():
        if not re.fullmatch(r"[0-9a-f]{64}", pin.get("sha256", "")):
            raise ValueError("invalid external SHA256: " + key)
        c = external[key]
        if (c["in-repo"] != "false" or c["version"] != pin["version"]
                or c["source"] != pin["url"]):
            raise ValueError("external pin mismatch: " + key)
    if (external["linux_rt"]["base"] != external["linux"]["name"]
            or not external["linux_rt"]["version"].startswith(external["linux"]["version"] + "-rt")):
        raise ValueError("RT patch base mismatch")
    doc = Path(REPO, "3rd/LEDGER.md").read_text()
    parts = doc.split("<!-- generated -->")
    if len(parts) != 3 or parts[1] != "\n" + ledger(comps) + "\n":
        raise ValueError("regenerate LEDGER.md with tools/deps/bundled.py ledger")
    with open(os.path.join(REPO, "NOTICE"), encoding="utf-8") as f:
        notice = f.read()
    for c in comps:
        prefix = f'  {c["name"]} {c["version"]} ({c["license"]}) '
        if not any(line.startswith(prefix) for line in notice.splitlines()):
            print("FAIL: NOTICE missing or inconsistent entry for %r" % c["name"])
            return 1

    reuse_required = (
        "LICENSING.md",
        "REUSE.toml",
        *LICENSE_SHA256,
        "3rd/notices/musl-COPYRIGHT.txt",
        "3rd/notices/arm-musl-aarch64-MIT.txt",
        "3rd/notices/cjson-LICENSE.txt",
        "3rd/notices/zlib-LICENSE.txt",
        "tools/ramfs-release.allowlist",
    )
    for rel in reuse_required:
        p = os.path.join(REPO, rel)
        if not os.path.isfile(p) or os.path.getsize(p) == 0:
            print("FAIL: missing or empty compliance file: %s" % rel)
            return 1

    root = Path(REPO)
    for rel, expected in LICENSE_SHA256.items():
        if hashlib.sha256((root / rel).read_bytes()).hexdigest() != expected:
            print("FAIL: license SHA-256 mismatch: %s" % rel)
            return 1

    license_path = root / "LICENSE"
    if not license_path.is_file() or license_path.read_bytes() != (root / "LICENSES/GPL-2.0-only.txt").read_bytes():
        print("FAIL: LICENSE does not match full LICENSES/GPL-2.0-only.txt")
        return 1

    allowlist_bins = ["tools/ramfs/" + name for name in
                      load_allowlist(root / "tools/ramfs-release.allowlist")
                      if name.startswith("bin/")]

    toml_targets = sorted(inrepo_artifacts) + [
        "3rd/notices/musl-COPYRIGHT.txt",
        "3rd/notices/arm-musl-aarch64-MIT.txt",
        "3rd/notices/cjson-LICENSE.txt",
        "3rd/notices/zlib-LICENSE.txt",
        "tools/ramfs-release.allowlist",
    ] + allowlist_bins
    err = validate_reuse_toml(os.path.join(REPO, "REUSE.toml"), toml_targets)
    if err:
        print(err)
        return 1

    print("sbom: %d components, %d in-repo (sha256 + bidirectional ok), %d out-repo "
          "(GPL isolated)" % (len(comps), len(inrepo_artifacts),
                              len(comps) - len(inrepo_artifacts)))
    print("sbom: NOTICE aggregated, LICENSE full-text + REUSE.toml — ALL GREEN")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (ValueError, KeyError, OSError) as exc:
        sys.exit(f"FAIL: {exc}")
