#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
# Boot the extracted archive to catch missing release files.
set -euo pipefail
REPO="$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd)"
. "$REPO/scripts/lib/work-paths.sh"
VER="$(cat "$REPO/VERSION")"
OUT="$REPO/release"
ALLOWLIST_REL="tools/ramfs-release.allowlist"
mkdir -p -- "$OUT"
STAGE="$(mktemp -d -- "$ESHINE_TMP_DIR/release-XXXXXX")"
PUB_STAGE="$(mktemp -d -- "$OUT/.release-stage.XXXXXX")"
trap 'rm -rf -- "$STAGE" "$PUB_STAGE"' EXIT

SRC="$STAGE/src"
SRC_TAR="$STAGE/eshine-os-$VER-src.tar.gz"
mkdir -p "$SRC"

if git -C "$REPO" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
    COMMIT_SHA="$(git -C "$REPO" rev-parse HEAD)"
    git -C "$REPO" archive --format=tar "$COMMIT_SHA" | tar -x -C "$SRC"
    git -C "$REPO" archive --format=tar.gz --prefix="eshine-os-$VER/" \
        -o "$SRC_TAR" "$COMMIT_SHA"
else
    COMMIT_SHA="snapshot"
    tar -C "$REPO" \
        --exclude='./build' --exclude='.git' --exclude='.work' --exclude='release' \
        --exclude='*.o' --exclude='*.d' --exclude='*.elf' --exclude='*.bin' \
        --exclude='rtos/ramfs.cpio' --exclude='tools/ramfs/bin/busybox' \
        --exclude='tools/ramfs/bin/rtctl' --exclude='tools/ramfs/bin/rttest' \
        -cf - . | tar -C "$SRC" -xf -
    tar -C "$STAGE" --transform="s|^src|eshine-os-$VER|" -czf "$SRC_TAR" src
fi

echo "== isolated build (3rd x3 + make demos + make -B with allowlist) =="
quiet() { local log="$1"; shift; "$@" > "$log" 2>&1 || {
    echo "== $1 failed, tail $log =="; tail -20 "$log"; exit 1; }; }
(
    cd "$SRC"
    quiet "$ESHINE_LOG_DIR/release-musl.log" bash tools/deps/build-musl.sh
    quiet "$ESHINE_LOG_DIR/release-cjson.log" bash tools/deps/build-cjson.sh
    quiet "$ESHINE_LOG_DIR/release-zlib.log" bash tools/deps/build-zlib.sh
    quiet "$ESHINE_LOG_DIR/release-demos.log" make demos
    quiet "$ESHINE_LOG_DIR/release-make.log" \
        make ESHINE_PROFILE=4c RAMFS_ALLOWLIST="$ALLOWLIST_REL" -B
)
grep -qE "warning:|error:" "$ESHINE_LOG_DIR/release-make.log" && {
    echo "build not clean (warnings/errors in make -B)" >&2; exit 1; }

IMG="$PUB_STAGE/eshine-os-$VER"
python3 "$SRC/tools/image/assemble_release.py" "$SRC" "$IMG" "$SRC_TAR" "$VER" "$COMMIT_SHA"

echo "== pack staged release/eshine-os-$VER.tar.gz =="
TAR_STAGE="$PUB_STAGE/eshine-os-$VER.tar.gz"
tar -czf "$TAR_STAGE" -C "$PUB_STAGE" "eshine-os-$VER"
[ -s "$TAR_STAGE" ] || { echo "tar missing" >&2; exit 2; }

echo "== boot smoke from the packed release (unpack to a fresh dir) =="
BOOT="$STAGE/unpack"
mkdir -p "$BOOT"
tar -xzf "$TAR_STAGE" -C "$BOOT"
PYTHONPATH="$REPO/tools/verify" python3 - "$BOOT/eshine-os-$VER" "$ESHINE_LOG_DIR/release-boot.log" <<'PYEOF'
import sys

from gatesuite.session import QemuSession

img, log_path = sys.argv[1:3]
run = img + "/run.sh"
sock_path = img + "/eshine-release.sock"
session = QemuSession([run, sock_path], sock_path, log_path, name="release-boot")
try:
    session.start(b"hypervisor> ", connect_timeout_s=30.0, banner_timeout_s=30.0, retries=1)
    p = session.mark()
    session.send("vmcreate 0\n")
    session.expect("vm0: CREATED", 15.0, start=p)
    p = session.mark()
    session.send("vmrun 0\n")
    session.expect("rtos: up", 30.0, start=p)
    session.expect("init: minimal recovery image", 20.0, start=p)
    p = session.mark()
    session.send("vmconsole 0\n")
    session.expect("console -> vm", 10.0, start=p)
    p = session.mark()
    session.send("\n")
    session.expect("rescue> ", 20.0, start=p)
    p = session.mark()
    session.send("hello\n")
    session.expect("musl: hello from /bin/hello", 60.0, start=p)
    session.expect("run: exited code=0", 15.0, start=p)
finally:
    session.close()
print("release: unpacked tar boots end-to-end (musl hello) — RELEASE OK")
PYEOF

echo "== publish verified release into $OUT =="
mv -f -- "$TAR_STAGE" "$OUT/eshine-os-$VER.tar.gz"
OLD_IMG=""
if [ -e "$OUT/eshine-os-$VER" ]; then
    OLD_IMG="$PUB_STAGE/old-eshine-os-$VER"
    mv -- "$OUT/eshine-os-$VER" "$OLD_IMG"
fi
mv -- "$IMG" "$OUT/eshine-os-$VER"
echo "release: $OUT/eshine-os-$VER.tar.gz"
