#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
set -e
REPO="$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd)"
. "$REPO/scripts/lib/work-paths.sh"
TAG="eshine-build:$(cat "$REPO/VERSION")"

command -v docker > /dev/null || { echo "docker not installed" >&2; exit 2; }
docker info > /dev/null 2>&1 || { echo "docker daemon not reachable" >&2; exit 2; }

pin_of() {
    awk -v n="  - name: $1" 'index($0, n) {grab=1} grab && /^    version: / {sub(/^    version: /, ""); print; exit}' \
        "$REPO/3rd/manifest.yaml"
}
GCC_PIN="$(pin_of gcc)"
BINUTILS_PIN="$(pin_of binutils)"
QEMU_PIN="$(pin_of qemu)"
[ -n "$GCC_PIN" ] && [ -n "$BINUTILS_PIN" ] && [ -n "$QEMU_PIN" ] || {
    echo "manifest.yaml pin extraction failed" >&2; exit 2; }

echo "== docker build: $TAG (ubuntu:24.04 + pinned cross toolchain) =="
docker build -q -t "$TAG" -f "$REPO/docker/Dockerfile.build" "$REPO" > /dev/null

# Use the host UID and GID so build outputs belong to the caller.
docker run --rm -e GCC_PIN="$GCC_PIN" -e BINUTILS_PIN="$BINUTILS_PIN" \
    -e QEMU_PIN="$QEMU_PIN" \
    --user "$(id -u):$(id -g)" \
    -v "$REPO":/src -v "$ESHINE_WORK":/work -e ESHINE_WORK=/work \
    -w /src "$TAG" bash -ec '
    quiet() { local log="$1"; shift; "$@" > "$log" 2>&1 || {
        echo "== $1 failed, tail $log =="; tail -20 "$log"; exit 20; }; }

    echo "== toolchain audit: container vs 3rd/manifest.yaml pin =="
    gccv=$(aarch64-linux-gnu-gcc -dumpfullversion)
    ldv=$(aarch64-linux-gnu-ld --version | sed -n "1s/.* \([0-9][0-9.]*\)$/\1/p")
    qv=$(qemu-system-aarch64 --version | sed -n "1s/^QEMU emulator version \([0-9.]*\).*/\1/p")
    [ "$gccv" = "$GCC_PIN" ] || { echo "gcc pin mismatch: $gccv != $GCC_PIN"; exit 10; }
    [ "$ldv" = "$BINUTILS_PIN" ] || { echo "binutils pin mismatch: $ldv != $BINUTILS_PIN"; exit 11; }
    [ "$qv" = "$QEMU_PIN" ] || { echo "qemu pin mismatch: $qv != $QEMU_PIN"; exit 12; }
    echo "pin ok: gcc $gccv / binutils $ldv / qemu $qv"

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
