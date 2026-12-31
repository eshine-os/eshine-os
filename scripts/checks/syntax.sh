#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
set -euo pipefail
cd "$(dirname "$0")/../.."

# Check each implementation once, including nested tools in source archives.
find docker scripts tools tests -path tools/ramfs -prune -o -type f -name '*.sh' -print0 |
    xargs -0 -r -n 1 bash -n
find docker scripts tools tests -path tools/ramfs -prune -o -type f -name '*.py' -print0 |
    xargs -0 -r python3 -m py_compile
