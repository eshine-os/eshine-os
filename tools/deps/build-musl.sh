#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
# Build and install musl only; userland demos are linked by `make demos`.
# Use the full cross prefix for binutils because the musl target alone selects
# aarch64-ar.
set -euo pipefail
REPO="$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd)"
. "$REPO/scripts/lib/work-paths.sh"
WORK="$ESHINE_MUSL_DIR"
CROSS=${CROSS:-aarch64-linux-gnu-}

mkdir -p "$WORK"
cd "$WORK"
if [ ! -d musl-1.2.5 ]; then
    tar xf "$REPO/3rd/musl-1.2.5.tar.gz"
fi
cd musl-1.2.5
if [ ! -f lib/libc.a ]; then
    # Force wrapper generation because the link step needs musl-gcc.specs even
    # on hosts without libc headers.
    CC="${CROSS}gcc" ./configure --target=aarch64 --disable-shared \
        --prefix="$WORK/inst" --enable-wrapper=gcc
    sed -i "s|^AR = .*|AR = ${CROSS}ar|; s|^RANLIB = .*|RANLIB = ${CROSS}ranlib|" \
        config.mak
    make -j"$(nproc)"
    make install
fi
