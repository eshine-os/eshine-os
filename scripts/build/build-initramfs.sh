#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
# Match the fixed initrd range in eshine-linux.dts.
set -euo pipefail
REPO="$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd)"
. "$REPO/scripts/lib/work-paths.sh"
. "$REPO/scripts/lib/fetch-artifact.sh"
VER=1.36.1
DIR="$ESHINE_LINUX_DIR"
SLOT=$((8 * 1024 * 1024))

if [ ! -s "$REPO/tools/ramfs/bin/udpdemo" ]; then
    echo "missing bin/udpdemo; run make udp-demo first" >&2
    exit 1
fi
mkdir -p "$DIR"
cd "$DIR"
if [ ! -d "busybox-${VER}" ]; then
    fetch_artifact busybox "$DIR/busybox-${VER}.tar.bz2" \
        "$ESHINE_DOWNLOAD_DIR/busybox-${VER}.tar.bz2" \
        "$ESHINE_LINUX_DIR/busybox-${VER}.tar.bz2"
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
cp "$REPO/tools/ramfs/bin/udpdemo" "$ROOT/bin/udpdemo"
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
INITRAMFS_TMP=$(mktemp -- "$DIR/initramfs.cpio.tmp.XXXXXX")
trap 'rm -f -- "$INITRAMFS_TMP"' EXIT
python3 "$REPO/tools/image/mkinitcpio.py" "$ROOT" --size "$SLOT" \
        --dev console:5:1 --dev null:1:3 --dev dev/null:1:3 \
        --dev dev/mem:1:1 > "$INITRAMFS_TMP"

python3 "$REPO/tools/image/check_initramfs.py" "$INITRAMFS_TMP" --udp
mv -f -- "$INITRAMFS_TMP" "$DIR/initramfs.cpio"
trap - EXIT
