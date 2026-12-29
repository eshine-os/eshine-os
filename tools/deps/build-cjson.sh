#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
set -euo pipefail
REPO="$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd)"
. "$REPO/scripts/lib/work-paths.sh"
WORK="$ESHINE_CJSON_DIR"
CROSS=${CROSS:-aarch64-linux-gnu-}
MUSL=$(realpath "$ESHINE_MUSL_DIR")
mkdir -p "$WORK"
WORK=$(realpath "$WORK")
tmp=$(mktemp -d "$WORK/.source.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
src=$(python3 "$REPO/tools/deps/bundled.py" extract cjson "$tmp")
cd "$src"
echo "== 编 libcjson.a(CC 携 musl 头;窗口语境同 busybox 配方)=="
${CROSS}gcc -O2 -c -I. \
    -isystem "$MUSL/inst/include" \
    -specs "$MUSL/inst/lib/musl-gcc.specs" \
    -o "$tmp/cJSON.o" cJSON.c
${CROSS}ar rcs "$tmp/libcjson.a" "$tmp/cJSON.o"
LC_ALL=C ${CROSS}readelf -h "$tmp/cJSON.o" | grep -E "Machine|Type"
mkdir -p "$WORK/include"
cp cJSON.h "$WORK/include/"
mv "$tmp/libcjson.a" "$WORK/libcjson.a"
echo "== 产物: $WORK/libcjson.a =="
