#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
# Build the static archive directly to avoid host configure probes.
set -euo pipefail
REPO="$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd)"
. "$REPO/scripts/lib/work-paths.sh"
WORK="$ESHINE_ZLIB_DIR"
CROSS=${CROSS:-aarch64-linux-gnu-}
MUSL="$ESHINE_MUSL_DIR"
VER=1.3.1

mkdir -p "$WORK"
cd "$WORK"
if [ ! -d zlib-${VER} ]; then
    tar xf "$REPO/3rd/zlib-${VER}-core.tar.gz"
fi
cd zlib-${VER}

echo "== 编 libz.a(核心源直编;CC 携 musl 头)=="
SRCS=(adler32.c crc32.c deflate.c infback.c inffast.c inflate.c inftrees.c
      trees.c zutil.c compress.c uncompr.c)
OBJS=()
for s in "${SRCS[@]}"; do
    "${CROSS}gcc" -O2 -c -I. \
        -isystem "$MUSL/inst/include" \
        -specs "$MUSL/inst/lib/musl-gcc.specs" \
        -o "$WORK/${s%.c}.o" "$s"
    OBJS+=("$WORK/${s%.c}.o")
done
"${CROSS}ar" rcs "$WORK/libz.a" "${OBJS[@]}"
echo "== 产物: $WORK/libz.a =="
