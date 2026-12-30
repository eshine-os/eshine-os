# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Canonical release RAMFS paths shared by packers and compliance checks."""
from pathlib import Path, PurePosixPath


def load_allowlist(path):
    items = set()
    for raw in Path(path).read_text(encoding="utf-8").splitlines():
        name = raw.strip()
        if not name or name.startswith("#"):
            continue
        rel = PurePosixPath(name)
        if (not rel.parts or rel.is_absolute() or ".." in rel.parts
                or str(rel) != name or name in items):
            raise ValueError("invalid or duplicate allowlist path: " + name)
        items.add(name)
    if not items:
        raise ValueError("empty allowlist: " + str(path))
    return sorted(items)
