#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
# Use the full cross prefix for binutils. The musl target alone selects
# aarch64-ar.
set -e
REPO="$(cd "$(dirname "$0")/.." && pwd)"
. "$REPO/scripts/env.sh"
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
    CC=${CROSS}gcc ./configure --target=aarch64 --disable-shared \
        --prefix="$WORK/inst" --enable-wrapper=gcc
    sed -i "s|^AR = .*|AR = ${CROSS}ar|; s|^RANLIB = .*|RANLIB = ${CROSS}ranlib|" \
        config.mak
    make -j"$(nproc)"
    make install
fi

echo "== 链接 hello(窗口链接脚本 0x40C00000)=="
cd "$REPO"
LINK_MAP=${LINK_MAP:-0}
map_flag() {
    [ "$LINK_MAP" = "1" ] && printf '%s' "-Wl,-Map=$ESHINE_LOG_DIR/$1.map"
}
${CROSS}gcc -static -O2 -fno-asynchronous-unwind-tables \
    -isystem "$WORK/inst/include" \
    -specs "$WORK/inst/lib/musl-gcc.specs" \
    $(map_flag hello) \
    -T tools/build-musl-link.lds -Wl,-z,max-page-size=0x1000 \
    -o tools/ramfs/bin/hello tools/ramfs-hello.c -lc
LC_ALL=C ${CROSS}readelf -lW tools/ramfs/bin/hello | head -12
echo "== 产物: tools/ramfs/bin/hello =="

echo "== 链接 pt(站35 pthread demo,同窗口脚本)=="
${CROSS}gcc -static -O2 -fno-asynchronous-unwind-tables \
    -isystem "$WORK/inst/include" \
    -specs "$WORK/inst/lib/musl-gcc.specs" \
    $(map_flag pt) \
    -T tools/build-musl-link.lds -Wl,-z,max-page-size=0x1000 \
    -o tools/ramfs/bin/pt tools/ramfs-pt.c -lpthread -lc
echo "== 产物: tools/ramfs/bin/pt =="
LC_ALL=C ${CROSS}readelf -lW tools/ramfs/bin/pt | grep -c LOAD

echo "== 链接 initmark/beat(站40:inittab sysinit/respawn 活证件)=="
for prog in initmark beat; do
    ${CROSS}gcc -static -O2 -fno-asynchronous-unwind-tables \
        -isystem "$WORK/inst/include" \
        -specs "$WORK/inst/lib/musl-gcc.specs" \
        $(map_flag "$prog") \
        -T tools/build-musl-link.lds -Wl,-z,max-page-size=0x1000 \
        -o "tools/ramfs/bin/$prog" "tools/ramfs-$prog.c" -lc
done
echo "== 产物: tools/ramfs/bin/{initmark,beat} =="

echo "== 链接 sockdemo(站57:AF_UNIX 八门真号判据件)=="
${CROSS}gcc -static -O2 -fno-asynchronous-unwind-tables \
    -isystem "$WORK/inst/include" \
    -specs "$WORK/inst/lib/musl-gcc.specs" \
    $(map_flag sockdemo) \
    -T tools/build-musl-link.lds -Wl,-z,max-page-size=0x1000 \
    -o tools/ramfs/bin/sockdemo tools/ramfs-sockdemo.c -lc
echo "== 产物: tools/ramfs/bin/sockdemo =="

echo "== 链接 jsontest/ztest(站59:生态件消费者;cJSON+zlib 静态链)=="
CJSON="$(cd "$(dirname "$0")" && pwd)/build-cjson.sh"
ZLIB="$(cd "$(dirname "$0")" && pwd)/build-zlib.sh"
bash "$CJSON" >/dev/null
bash "$ZLIB" >/dev/null
${CROSS}gcc -static -O2 -fno-asynchronous-unwind-tables \
    -isystem "$WORK/inst/include" \
    -I"$ESHINE_CJSON_DIR/cJSON-1.7.18" \
    -specs "$WORK/inst/lib/musl-gcc.specs" \
    $(map_flag jsontest) \
    -T tools/build-musl-link.lds -Wl,-z,max-page-size=0x1000 \
    -o tools/ramfs/bin/jsontest tools/ramfs-jsontest.c \
    "$ESHINE_CJSON_DIR/libcjson.a" -lc
${CROSS}gcc -static -O2 -fno-asynchronous-unwind-tables \
    -isystem "$WORK/inst/include" \
    -I"$ESHINE_ZLIB_DIR/zlib-1.3.1" \
    -specs "$WORK/inst/lib/musl-gcc.specs" \
    $(map_flag ztest) \
    -T tools/build-musl-link.lds -Wl,-z,max-page-size=0x1000 \
    -o tools/ramfs/bin/ztest tools/ramfs-ztest.c \
    "$ESHINE_ZLIB_DIR/libz.a" -lc
echo "== 产物: tools/ramfs/bin/{jsontest,ztest} =="
