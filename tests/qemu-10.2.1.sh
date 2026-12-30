#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
set -euo pipefail
cd "$(dirname "$0")/.."
export ESHINE_QEMU="${1:-qemu-system-aarch64}"
version=$("$ESHINE_QEMU" --version)
if [[ ! $version =~ ^QEMU[[:space:]]emulator[[:space:]]version[[:space:]]10\.2\.1([[:space:]]|$) ]]; then
    echo "Expected QEMU 10.2.1, got ${version%%$'\n'*}" >&2
    exit 1
fi
. "$PWD/scripts/env.sh"
exec python3 tests/qemu_lock.py "$ESHINE_RUN_DIR" python3 tools/verify/gate_suite.py --suite smoke --strict-artifacts
