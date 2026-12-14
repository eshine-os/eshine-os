#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Check component metadata, archive hashes and license notices."""
import fnmatch
import glob
import hashlib
import os
import re
import sys
import tomllib

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

REQUIRED_FIELDS = ("name", "version", "license", "source", "in-repo")
FORBIDDEN_INREPO_RE = re.compile(r"^(?:A?L?GPL|BSL)(?:-|$)", re.IGNORECASE)
FORBIDDEN_V3_RE = re.compile(r"^(?:A?L?GPL)-3\.0", re.IGNORECASE)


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
                cur[m.group(1)] = m.group(2).strip()
    if cur:
        comps.append(cur)
    return comps


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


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
            actual = sha256_file(art)
            if actual != c["sha256"]:
                print("FAIL: sha256 mismatch: %s (ledger %s, actual %s)"
                      % (c["name"], c["sha256"], actual))
                return 1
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

    with open(os.path.join(REPO, "NOTICE"), encoding="utf-8") as f:
        notice = f.read()
    for c in comps:
        if c["name"] not in notice:
            print("FAIL: NOTICE missing component %r" % c["name"])
            return 1

    reuse_required = (
        "LICENSING.md",
        "REUSE.toml",
        "LICENSES/GPL-2.0-only.txt",
        "LICENSES/BSD-2-Clause.txt",
        "LICENSES/MIT.txt",
        "LICENSES/Zlib.txt",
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

    lic_path = os.path.join(REPO, "LICENSE")
    gpl_ref_path = os.path.join(REPO, "LICENSES/GPL-2.0-only.txt")
    with open(lic_path, "rb") as f1, open(gpl_ref_path, "rb") as f2:
        lic_bytes = f1.read()
        gpl_ref_bytes = f2.read()
    if len(lic_bytes) < 15000 or lic_bytes != gpl_ref_bytes:
        print("FAIL: LICENSE does not match full LICENSES/GPL-2.0-only.txt")
        return 1

    allowlist_bins = []
    with open(os.path.join(REPO, "tools/ramfs-release.allowlist"), encoding="utf-8") as f:
        for ln in f:
            s = ln.strip()
            if s.startswith("bin/"):
                allowlist_bins.append("tools/ramfs/" + s)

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
    sys.exit(main())
