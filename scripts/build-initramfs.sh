#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
# Match the fixed initrd range in eshine-linux.dts.
set -euo pipefail
REPO="$(cd "$(dirname "$0")/.." && pwd)"
. "$REPO/scripts/env.sh"
VER=1.36.1
DIR="$ESHINE_LINUX_DIR"
SLOT=$((8 * 1024 * 1024))
BB_URL="https://busybox.net/downloads/busybox-${VER}.tar.bz2"
CURL=(curl -fL --retry 3)
curl_head_ok() { curl -sI --max-time 8 "$1" 2>/dev/null | head -1 | grep -q " 200"; }

mkdir -p "$DIR"
cd "$DIR"
if [ ! -d "busybox-${VER}" ]; then
    if [ ! -f "busybox-${VER}.tar.bz2" ]; then
        for cand in "$ESHINE_DOWNLOAD_DIR/busybox-${VER}.tar.bz2" \
                    "$ESHINE_LINUX_DIR/busybox-${VER}.tar.bz2"; do
            [ -f "$cand" ] || continue
            cp --update=none "$cand" "busybox-${VER}.tar.bz2" 2>/dev/null || \
                cp -n "$cand" "busybox-${VER}.tar.bz2"
            break
        done
    fi
    if [ ! -f "busybox-${VER}.tar.bz2" ]; then
        if ! curl_head_ok "$BB_URL"; then
            if [ -n "${ESHINE_PROXY:-}" ]; then
                CURL+=(-x "$ESHINE_PROXY")
            elif ! wget -q -T 20 --spider "$BB_URL"; then
                echo "ERROR: 无法直连 $BB_URL(curl/wget 均不通;可设 ESHINE_PROXY)" >&2
                exit 1
            fi
        fi
        echo "== 下载 busybox ${VER} =="
        if ! "${CURL[@]}" -o "busybox-${VER}.tar.bz2" "$BB_URL"; then
            rm -f "busybox-${VER}.tar.bz2"
            wget -q -T 120 -O "busybox-${VER}.tar.bz2" "$BB_URL"
        fi
    fi
    BB_SHA=$(python3 -c "import json;print(json.load(open('$REPO/tools/artifacts.json'))['busybox']['sha256'])")
    echo "$BB_SHA  busybox-${VER}.tar.bz2" | sha256sum -c -
    echo "== 解压 =="
    tar xf "busybox-${VER}.tar.bz2"
fi

# Reuse the RTOS binary when available to avoid requiring target glibc
# headers.
if [ ! -f "$REPO/tools/ramfs/bin/busybox" ]; then
    cd "busybox-${VER}"
    echo "== defconfig + STATIC(aarch64 交叉) =="
    make ARCH=arm64 CROSS_COMPILE="$CROSS" defconfig
    sed -i 's/^# CONFIG_STATIC is not set/CONFIG_STATIC=y/' .config
    # BusyBox tc needs CBQ definitions missing from newer kernel headers.
    sed -i 's/^CONFIG_TC=y/# CONFIG_TC is not set/' .config
    make ARCH=arm64 CROSS_COMPILE="$CROSS" -j"$(nproc)"
else
    echo "== busybox: vm0 musl 精选集在位,跳过 glibc 自建 =="
fi

ROOT="$DIR/initramfs-root"
echo "== 组装 rootfs =="
rm -rf "$ROOT"
mkdir -p "$ROOT/bin" "$ROOT/dev" "$ROOT/proc" "$ROOT/sys" "$ROOT/tmp" \
         "$ROOT/mnt" "$ROOT/root" "$ROOT/etc"
if [ -f "$REPO/tools/ramfs/bin/busybox" ]; then
    cp "$REPO/tools/ramfs/bin/busybox" "$ROOT/bin/busybox"
    echo "== busybox: vm0 同字节 musl 精选集(双世界判据面) =="
else
    cp busybox "$ROOT/bin/busybox"
    echo "== busybox: 本地 glibc 构建(站 15 原配方) =="
fi
# Use the same input for checksum tests in both guests.
mkdir -p "$ROOT/etc"
cp "$REPO/tools/ramfs/etc/motd" "$ROOT/etc/motd"
cp "$REPO/tools/ramfs/bin/hello" "$ROOT/bin/hello"
if [ -f "$REPO/tools/ramfs/bin/udpdemo" ]; then
    cp "$REPO/tools/ramfs/bin/udpdemo" "$ROOT/bin/udpdemo"
fi
cat > "$ROOT/init" <<'EOF_INIT'
#!/bin/sh
mount -t proc proc /proc
mount -t sysfs sysfs /sys
exec /bin/sh
EOF_INIT
chmod 755 "$ROOT/init"
for cmd in sh cat echo ls uname mount umount ps free sleep ifconfig ping; do
    ln -sf busybox "$ROOT/bin/$cmd"
done

echo "== 打包 newc(定长 ${SLOT} 槽) =="
python3 "$REPO/tools/mkinitcpio.py" "$ROOT" --size "$SLOT" \
        --dev console:5:1 --dev null:1:3 --dev dev/null:1:3 \
        --dev dev/mem:1:1 > "$DIR/initramfs.cpio"

size=$(stat -c%s "$DIR/initramfs.cpio")
echo "== 产物: $DIR/initramfs.cpio ($size 字节;硬门 <= ${SLOT}) =="
if [ "$size" -ne "$SLOT" ]; then
    echo "FAIL: 定长槽契约破坏(须恰好 ${SLOT})"
    exit 1
fi
