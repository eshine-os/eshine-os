#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
#
# Local/container smoke: host boot + EL2 MMU + VM0 boot, requires BusyBox
# (make prepare-smoke).  The full green suite is scripts/ci/ci-gates.sh.
#
# Env:
#   CI_GATES        optional comma-separated gate IDs or subsystems
#   CI_NO_BUILD=1   skip the build (caller already built)
set -euo pipefail

REPO="$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd)"
cd "$REPO"

if [ "${CI_NO_BUILD:-0}" != "1" ]; then
    make ESHINE_PROFILE="${ESHINE_PROFILE:-4c}" -j"$(nproc)"
fi

bash scripts/checks/syntax.sh

if [ -n "${CI_GATES:-}" ]; then
    python3 tools/verify/gate_suite.py --strict-artifacts --gates "${CI_GATES}"
else
    python3 tools/verify/gate_suite.py --strict-artifacts --suite smoke
fi
