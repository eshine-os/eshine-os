#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
#
# Fixture-based gate suite entry for cloud CI (GitHub Actions / Gitee Go).
# Modes:
#   prepare   build the tree + external artifacts (Linux Image, initramfs,
#             musl busybox, cJSON/zlib); static checks
#   run       run the selected suite with strict artifact gating
#   all       prepare + run (default)
#
# Env:
#   CI_SUITE       smoke | green | heavy | all   (default green)
#   CI_RETRIES     gate retries                  (default 3)
#   CI_BOOT_RETRIES fixture boot retries          (default 6)
#   CI_SKIP_FETCH  1 = artifacts already restored from cache (default 0)
#   CI_SHARD       K/N = run weight-balanced shard K of N (default: whole suite)
set -euo pipefail

REPO="$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd)"
cd "$REPO"
MODE="${1:-all}"

if [ "$MODE" = "prepare" ] || [ "$MODE" = "all" ]; then
    # Order matters: the kernel embeds the profile RAMFS at link time.  The
    # external artifacts (busybox in tools/ramfs/bin, musl demos) must
    # exist BEFORE make packs the ramfs, otherwise every `run /bin/...`
    # gate fails with "run: open failed" against a busybox-less image.
    if [ "${CI_SKIP_FETCH:-0}" != "1" ]; then
        scripts/bootstrap.sh --fetch
        bash scripts/build/build-linux-rt.sh --if-needed
    else
        make udp-demo
        bash scripts/build/build-initramfs.sh
    fi
    bash scripts/build/build-full-initramfs.sh --if-needed
    make -j"$(nproc)" ESHINE_PROFILE=8c4g all
    make ESHINE_PROFILE="${ESHINE_PROFILE:-4c}" -j"$(nproc)"

    # Hard artifact assertion: never run the suite against a ramfs that
    # lacks busybox.  A cache/order regression here is a silent fixture
    # defect that would fail ~9 gates with a misleading "open failed".
    ramfs="build/qemu_virt/${ESHINE_PROFILE:-4c}/ramfs.cpio"
    if ! cpio -it --quiet < "$ramfs" | grep -qx 'bin/busybox'; then
        echo "FATAL: $ramfs has no bin/busybox;" >&2
        echo "       run tools/deps/build-busybox.sh, then make, before the suite" >&2
        exit 1
    fi

    bash scripts/checks/syntax.sh
fi

if [ "$MODE" = "run" ] || [ "$MODE" = "all" ]; then
    SHARD=()
    if [ -n "${CI_SHARD:-}" ]; then
        SHARD=(--shard "${CI_SHARD}")
    fi
    python3 tools/verify/gate_suite.py \
        --suite "${CI_SUITE:-green}" \
        "${SHARD[@]}" \
        --retries "${CI_RETRIES:-3}" \
        --boot-retries "${CI_BOOT_RETRIES:-6}" \
        --strict-artifacts \
        --json "${CI_RESULT_JSON:-$PWD/.work/logs/gates-summary.json}"
fi