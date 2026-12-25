#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
# Linux-only userland. Keep VM0 and the fixture initramfs unchanged.
set -euo pipefail
REPO="$(cd "$(dirname "$0")/../.." && pwd)"
. "$REPO/scripts/lib/work-paths.sh"
. "$REPO/scripts/lib/fetch-artifact.sh"
dir="$ESHINE_LINUX_DIR"
image="$dir/full.cpio"
if [[ ${1:-} == --if-needed && -f $image && $(stat -c %s "$image") == 67108864 ]]; then
    fresh=true
    for input in "$0" "$REPO"/tools/{artifacts.json,verify/rt_period.c,image/{mkinitcpio,cpio_newc}.py,ramfs/bin/{hello,udpdemo}}; do
        [[ -f $input && $image -nt $input ]] || fresh=false
    done
    if "$fresh"; then exit 0; fi
fi
mkdir -p "$dir"
dir=$(realpath "$dir")
work=$(mktemp -d "$dir/full.XXXXXX")
trap 'rm -rf "$work"' EXIT
archive=busybox-1.36.1.tar.bz2
fetch_artifact busybox "$work/$archive" "$ESHINE_DOWNLOAD_DIR/$archive" "$dir/$archive"
tar xf "$work/$archive" -C "$work"
cd "$work/busybox-1.36.1"
root="$work/root"
build() { make ARCH=arm64 CROSS_COMPILE="$CROSS" "$@"; }
build defconfig
# Newer UAPI headers no longer provide CBQ.
sed -i 's/^CONFIG_TC=y/# CONFIG_TC is not set/' .config
build -j"$(nproc)"
build CONFIG_PREFIX="$root" install
mkdir -p "$root"/{lib,etc/init.d,dev,proc,sys,tmp,run,root,mnt,var/log}
for lib in ld-linux-aarch64.so.1 $("${CROSS}readelf" -d busybox |
    sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'); do
    cp -L "$("${CROSS}gcc" -print-file-name="$lib")" "$root/lib/$lib"
done
cp "$REPO/tools/ramfs/bin/"{hello,udpdemo} "$root/bin/"
"${CROSS}gcc" -O2 -Wall -Werror "$REPO/tools/verify/rt_period.c" -o "$root/bin/rt-period"
ln -s sbin/init "$root/init"
echo 'root:x:0:0:root:/root:/bin/sh' > "$root/etc/passwd"
echo 'root:x:0:' > "$root/etc/group"
cat > "$root/etc/inittab" <<'INIT'
::sysinit:/etc/init.d/rcS
::respawn:/sbin/syslogd -n
ttyAMA0::respawn:/bin/sh -l
::shutdown:/bin/umount -a -r
INIT
cat > "$root/etc/init.d/rcS" <<'RC'
#!/bin/sh
set -e
mount -t proc proc /proc
mount -t sysfs sysfs /sys
mount -t devtmpfs devtmpfs /dev
mkdir -p /dev/pts
mount -t devpts devpts /dev/pts
mount -t tmpfs tmpfs /run
chmod 1777 /tmp
echo 'Linux userland ready'
RC
chmod +x "$root/etc/init.d/rcS"
echo 'export HOME=/root PATH=/bin:/sbin:/usr/bin:/usr/sbin
cd "$HOME"' > "$root/etc/profile"
python3 "$REPO/tools/image/mkinitcpio.py" "$root" --size 67108864 \
    --dev dev/console:5:1 --dev dev/null:1:3 > "$work/full.cpio"
mv "$work/full.cpio" "$dir/full.cpio"
