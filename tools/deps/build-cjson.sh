#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
set -e
REPO="$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd)"
. "$REPO/scripts/lib/work-paths.sh"
WORK="$ESHINE_CJSON_DIR"
CROSS=${CROSS:-aarch64-linux-gnu-}
MUSL="$ESHINE_MUSL_DIR"
VER=1.7.18

mkdir -p "$WORK"
cd "$WORK"
if [ ! -d cJSON-${VER} ]; then
    tar xf "$REPO/3rd/cjson-${VER}.tar.gz"
fi
cd cJSON-${VER}

echo "== 编 libcjson.a(CC 携 musl 头;窗口语境同 busybox 配方)=="
${CROSS}gcc -O2 -c -I. \
    -isystem "$MUSL/inst/include" \
    -specs "$MUSL/inst/lib/musl-gcc.specs" \
    -o "$WORK/cJSON.o" cJSON.c
${CROSS}ar rcs "$WORK/libcjson.a" "$WORK/cJSON.o"
LC_ALL=C ${CROSS}readelf -h "$WORK/cJSON.o" | grep -E "Machine|Type"
echo "== 产物: $WORK/libcjson.a =="
