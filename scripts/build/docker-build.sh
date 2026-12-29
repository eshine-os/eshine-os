#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
set -e
REPO="$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd)"
container="$REPO/scripts/container.sh"
"$container" build
"$container" exec bash -ec '
    quiet() { local log="$1"; shift; "$@" > "$log" 2>&1 || {
        echo "== $1 failed, tail $log =="; tail -20 "$log"; exit 20; }; }

    echo "== rebuild from tree (3rd x3 + make demos + make -B) =="
    quiet /work/logs/musl.log bash tools/deps/build-musl.sh
    quiet /work/logs/cjson.log bash tools/deps/build-cjson.sh
    quiet /work/logs/zlib.log bash tools/deps/build-zlib.sh
    quiet /work/logs/demos.log make demos
    quiet /work/logs/make.log make ESHINE_PROFILE=4c -B
    grep -qE "warning:|error:" /work/logs/make.log && {
        echo "build not clean (warnings/errors in make -B)"; exit 21; }

    python3 tools/sbom-check.py
'
echo "docker: pinned toolchain in container, tree rebuilt clean, sbom ALL GREEN"
