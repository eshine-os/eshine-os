#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
# Both guests use the same static binary. Limit applets to fit the RTOS image.
set -euo pipefail
REPO="$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd)"
. "$REPO/scripts/lib/work-paths.sh"
. "$REPO/scripts/lib/fetch-artifact.sh"
WORK="$ESHINE_BUSYBOX_DIR"
MUSL="$ESHINE_MUSL_DIR"
CROSS=${CROSS:-aarch64-linux-gnu-}
VER=1.36.1
TARBALLS=("$ESHINE_DOWNLOAD_DIR/busybox-${VER}.tar.bz2" \
          "$ESHINE_LINUX_DIR/busybox-${VER}.tar.bz2")
BB_URL="https://busybox.net/downloads/busybox-${VER}.tar.bz2"

if [ ! -x "$MUSL/inst/bin/musl-gcc" ] || [ ! -f "$MUSL/inst/lib/musl-gcc.specs" ]; then
    echo "== musl 安装缺失,先跑 tools/deps/build-musl.sh =="
    "$REPO/tools/deps/build-musl.sh"
fi
SPECS="$MUSL/inst/lib/musl-gcc.specs"
# Expose the Linux UAPI headers without pulling in glibc headers.
SYSROOT="${ESHINE_SYSROOT:-/usr/aarch64-linux-gnu/include}"
mkdir -p "$WORK/uapi"
for d in linux asm asm-generic mtd scsi sound video rdma xen; do
    [ -d "$SYSROOT/$d" ] || continue
    rm -rf "$WORK/uapi/$d"
    cp -r "$SYSROOT/$d" "$WORK/uapi/$d"
done
CCFLAGS="$CROSS"gcc" -isystem $MUSL/inst/include -isystem $WORK/uapi -specs $SPECS"
LDFLAGS_WIN="-Wl,-z,noseparate-code -Wl,-Ttext-segment=0x40C00000"

mkdir -p "$WORK"
cd "$WORK"
fetch_artifact busybox "$WORK/busybox-${VER}.tar.bz2" "${TARBALLS[@]}"
rm -rf "busybox-${VER}"
tar xf "busybox-${VER}.tar.bz2"
cd "busybox-${VER}"

# VM0 has no terminal process groups. Wait for the foreground job by
# PID so a background applet cannot consume a console interrupt. Keep
# wait-any for nonblocking reaping and the other guest.
if ! grep -q 'waitproc(int block, int \*status, int target)' shell/ash.c; then
    sed -i '
        s/^waitproc(int block, int \*status)$/waitproc(int block, int *status, int target)/
        s/err = waitpid(-1, status, flags);/err = waitpid(target, status, flags);/
        /pid = waitproc(block, \&status);/c\
    {\
        int target = -1;\
        struct utsname os;\
        if (job && block == DOWAIT_BLOCK && uname(\&os) == 0\
         && strcmp(os.sysname, "eshine-os") == 0) {\
            int i;\
            for (i = 0; i < job->nprocs; i++) {\
                if (job->ps[i].ps_status == -1) {\
                    target = job->ps[i].ps_pid;\
                    break;\
                }\
            }\
        }\
        pid = waitproc(block, \&status, target);\
    }
    ' shell/ash.c
fi
grep -qF 'err = waitpid(target, status, flags);' shell/ash.c
grep -qF 'pid = waitproc(block, &status, target);' shell/ash.c

echo "== allnoconfig + STATIC + 精选 applet 表(站 40 精选集)=="
make ARCH=arm64 CROSS_COMPILE="$CROSS" allnoconfig >/dev/null
APPLETS="STATIC ECHO CAT LS DATE UNAME MD5SUM SLEEP TRUE FALSE PWD \
 WC HEAD TAIL TOUCH MKDIR RM CP MV LN STAT HEXDUMP DU DF \
 READLINK BASENAME DIRNAME ID WHOAMI TEST CLEAR SYNC \
 ASH FEATURE_EDITING FEATURE_TAB_COMPLETION FEATURE_EDITING_FANCY_PROMPT FEATURE_SH_STANDALONE \
 MOUNT UMOUNT \
 IFCONFIG PING FEATURE_FANCY_PING"
# Enable fancy ping for the -c and -W options.
sed -i "s/^# CONFIG_STATIC is not set/CONFIG_STATIC=y/" .config
for a in $APPLETS; do
    sed -i "s/^# CONFIG_$a is not set/CONFIG_$a=y/" .config
done
# Keep history in memory for the lifetime of one interactive shell.
sed -i "s/^CONFIG_FEATURE_EDITING_HISTORY=.*/CONFIG_FEATURE_EDITING_HISTORY=32/" .config
# Use NOEXEC so ash can dispatch applets without execve. Edit the source
# annotations because BusyBox regenerates applets.h.
flip_src() {
    grep -q -F "$3" "$2" && return 0
    sed -i "s@^$1\$@$3@" "$2"
    grep -q -F "$3" "$2" || { echo "FATAL: applet 类翻转未生效: $3"; exit 1; }
}
flip_src '//applet:IF_CAT(APPLET(cat, BB_DIR_BIN, BB_SUID_DROP))'\
         coreutils/cat.c\
         '//applet:IF_CAT(APPLET_NOEXEC(cat, cat, BB_DIR_BIN, BB_SUID_DROP, cat))'
flip_src '//applet:IF_SLEEP(APPLET(sleep, BB_DIR_BIN, BB_SUID_DROP))'\
         coreutils/sleep.c\
         '//applet:IF_SLEEP(APPLET_NOEXEC(sleep, sleep, BB_DIR_BIN, BB_SUID_DROP, sleep))'
flip_src '//applet:IF_WC(APPLET(wc, BB_DIR_USR_BIN, BB_SUID_DROP))'\
         coreutils/wc.c\
         '//applet:IF_WC(APPLET_NOEXEC(wc, wc, BB_DIR_USR_BIN, BB_SUID_DROP, wc))'
flip_src '//applet:IF_TAIL(APPLET(tail, BB_DIR_USR_BIN, BB_SUID_DROP))'\
         coreutils/tail.c\
         '//applet:IF_TAIL(APPLET_NOEXEC(tail, tail, BB_DIR_USR_BIN, BB_SUID_DROP, tail))'
flip_src '//applet:IF_DU(APPLET(du, BB_DIR_USR_BIN, BB_SUID_DROP))'\
         coreutils/du.c\
         '//applet:IF_DU(APPLET_NOEXEC(du, du, BB_DIR_USR_BIN, BB_SUID_DROP, du))'
flip_src '//applet:IF_IFCONFIG(APPLET(ifconfig, BB_DIR_SBIN, BB_SUID_DROP))'\
         networking/ifconfig.c\
         '//applet:IF_IFCONFIG(APPLET_NOEXEC(ifconfig, ifconfig, BB_DIR_SBIN, BB_SUID_DROP, ifconfig))'
flip_src '//applet:IF_PING(APPLET(ping, BB_DIR_BIN, BB_SUID_MAYBE))'\
         networking/ping.c\
         '//applet:IF_PING(APPLET_NOEXEC(ping, ping, BB_DIR_BIN, BB_SUID_MAYBE, ping))'
flip_src '//applet:IF_MOUNT(APPLET(mount, BB_DIR_BIN, IF_DESKTOP(BB_SUID_MAYBE) IF_NOT_DESKTOP(BB_SUID_DROP)))'\
         util-linux/mount.c\
         '//applet:IF_MOUNT(APPLET_NOEXEC(mount, mount, BB_DIR_BIN, BB_SUID_DROP, mount))'
# Discard stale applet tables before an incremental build.
rm -f include/applets.h include/applet_tables.h include/NUM_APPLETS.h applets/applet_tables
# 1.36.1 has oldconfig only. Its early EOF gives yes an expected SIGPIPE.
make ARCH=arm64 CROSS_COMPILE="$CROSS" oldconfig < <(yes '') >/dev/null

echo "== 构建(CC 携 musl 头+specs;LDFLAGS 窗基 0x40C00000)=="
make ARCH=arm64 CROSS_COMPILE="$CROSS" CC="$CCFLAGS" \
     EXTRA_LDFLAGS="$LDFLAGS_WIN" -j"$(nproc)" busybox_unstripped >"$WORK/build.log" 2>&1 || {
    rc=$?
    tail -n 30 "$WORK/build.log" >&2
    exit "$rc"
}
tail -n 5 "$WORK/build.log"

cp busybox_unstripped busybox
${CROSS}strip busybox
LC_ALL=C ${CROSS}readelf -lW busybox | grep -E "LOAD|Entry" | sed -n '1,8p'
sz=$(stat -c %s busybox)
echo "size: $sz bytes"
if [ "$sz" -gt 1500000 ]; then
    echo "WARN: 图像 >1.5MB,窗内账吃紧(0x40C00000+1.5MB=0x40D68000,栈 0x40D80000)"
fi
mkdir -p "$REPO/tools/ramfs/bin"
cp busybox "$REPO/tools/ramfs/bin/busybox"
echo "== 产物: tools/ramfs/bin/busybox(GPL:勿入 git;vm0 ramfs+vm2 initramfs 共用字节)=="
