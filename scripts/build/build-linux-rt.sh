#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
set -euo pipefail
REPO="$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd)"
. "$REPO/scripts/lib/work-paths.sh"
. "$REPO/scripts/lib/fetch-artifact.sh"
cd "$ESHINE_LINUX_DIR"
src=linux-6.6-rt15
exec 8>"$src.lock"
flock 8
if [[ ${1:-} == --if-needed && -s $src/arch/arm64/boot/Image && $src/arch/arm64/boot/Image -nt $REPO/scripts/build/build-linux-rt.sh ]]; then
    exit 0
fi
if [[ ! -d $src ]]; then
    fetch_artifact linux "$PWD/linux-6.6.tar.xz" "$ESHINE_DOWNLOAD_DIR/linux-6.6.tar.xz"
    fetch_artifact linux_rt "$PWD/patch-6.6-rt15.patch.xz" "$ESHINE_DOWNLOAD_DIR/patch-6.6-rt15.patch.xz"
    tmp=$(mktemp -d "$src.XXXXXX")
    trap 'rm -rf "$tmp"' EXIT
    tar -xf linux-6.6.tar.xz --strip-components=1 -C "$tmp"
    xz -dc patch-6.6-rt15.patch.xz | patch -d "$tmp" -p1 --batch --fuzz=0
    mv "$tmp" "$src"
    trap - EXIT
fi
cd "$src"
export ARCH=arm64 CROSS_COMPILE="$CROSS"
# VM1 has only the timer, GIC and serial console. Keep all drivers built in.
make tinyconfig
for option in EXPERT PREEMPT_RT HIGH_RES_TIMERS HZ_1000 ARM_PSCI_FW \
    TTY SERIAL_AMBA_PL011 SERIAL_AMBA_PL011_CONSOLE UNIX98_PTYS \
    BLK_DEV_INITRD BINFMT_ELF BINFMT_SCRIPT DEVTMPFS SHMEM TMPFS \
    PROC_FS SYSFS SYSCTL PRINTK POSIX_TIMERS FUTEX EPOLL SIGNALFD \
    TIMERFD EVENTFD AIO ADVISE_SYSCALLS MULTIUSER NET UNIX INET \
    KALLSYMS IKCONFIG IKCONFIG_PROC CPUSETS CGROUPS SMP; do
    scripts/config -e "$option"
done
make olddefconfig
grep -qx CONFIG_PREEMPT_RT=y .config
make -j"$(nproc)" Image
