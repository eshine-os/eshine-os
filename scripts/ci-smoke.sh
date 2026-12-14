#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
#
# Local/container smoke: host boot + EL2 MMU + VM0 boot, no external
# artifacts.  The full green suite is scripts/ci-gates.sh.
#
# Env:
#   CI_GATES        optional comma-separated gate IDs or subsystems
#   CI_NO_BUILD=1   skip the build (caller already built)
set -euo pipefail

REPO="$(cd "$(dirname "$0")/.." && pwd)"
cd "$REPO"

if [ "${CI_NO_BUILD:-0}" != "1" ]; then
    make -j"$(nproc)"
fi

bash -n scripts/*.sh tools/*.sh
python3 -m py_compile \
    tools/verify/*.py \
    tools/verify/gatesuite/*.py \
    tools/verify/gatesuite/gates/*.py \
    tools/verify/tests/*.py \
    tools/*.py scripts/*.py

if [ -n "${CI_GATES:-}" ]; then
    python3 tools/verify/gate_suite.py --gates "${CI_GATES}"
else
    python3 tools/verify/gate_suite.py --suite smoke
fi
