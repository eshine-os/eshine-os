#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
# Build the static archive directly to avoid host configure probes.
set -euo pipefail
REPO="$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd)"
. "$REPO/scripts/lib/work-paths.sh"
WORK="$ESHINE_ZLIB_DIR"
CROSS=${CROSS:-aarch64-linux-gnu-}
MUSL=$(realpath "$ESHINE_MUSL_DIR")
mkdir -p "$WORK"
WORK=$(realpath "$WORK")
tmp=$(mktemp -d "$WORK/.source.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
src=$(python3 "$REPO/tools/deps/bundled.py" extract zlib "$tmp")
cd "$src"
echo "== 编 libz.a(核心源直编;CC 携 musl 头)=="
SRCS=(adler32.c crc32.c deflate.c infback.c inffast.c inflate.c inftrees.c
      trees.c zutil.c compress.c uncompr.c)
OBJS=()
for s in "${SRCS[@]}"; do
    "${CROSS}gcc" -O2 -c -I. \
        -isystem "$MUSL/inst/include" \
        -specs "$MUSL/inst/lib/musl-gcc.specs" \
        -o "$tmp/${s%.c}.o" "$s"
    OBJS+=("$tmp/${s%.c}.o")
done
"${CROSS}ar" rcs "$tmp/libz.a" "${OBJS[@]}"
mkdir -p "$WORK/include"
cp zlib.h zconf.h "$WORK/include/"
mv "$tmp/libz.a" "$WORK/libz.a"
echo "== 产物: $WORK/libz.a =="
