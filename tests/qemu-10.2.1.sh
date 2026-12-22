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
common_git_dir=$(git -C "$PWD" rev-parse --path-format=absolute --git-common-dir 2>/dev/null || true)
if [[ -n $common_git_dir ]]; then
    lock_file="$common_git_dir/eshine-qemu.lock"
else
    . "$PWD/scripts/env.sh"
    lock_file="$ESHINE_RUN_DIR/eshine-qemu.lock"
fi
mkdir -p -- "$(dirname -- "$lock_file")"
exec 9>"$lock_file"
flock --exclusive 9
python3 tools/verify/gate_suite.py --suite smoke --strict-artifacts
