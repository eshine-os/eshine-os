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
import sys
from bundled import ZLIB_FILES, prune

if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.stderr.write("usage: prune-zlib.py <upstream.tar.gz> <core.tar.gz>\n")
        sys.exit(2)
    prune(sys.argv[1], sys.argv[2], ZLIB_FILES)
