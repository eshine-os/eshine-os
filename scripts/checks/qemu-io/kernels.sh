#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
set -euo pipefail
REPO=$(cd "$(dirname "$0")/../../.." && pwd)
. "$REPO/scripts/lib/work-paths.sh"
export ARCH=arm64 CROSS_COMPILE="$CROSS"
for src in linux-6.6-rt15 linux-6.6; do
    dst=$ESHINE_WORK/io-linux/$src
    mkdir -p "$ESHINE_WORK/io-linux"
    if [[ ! -d $dst ]]; then
        cp -a --reflink=auto "$ESHINE_LINUX_DIR/$src" "$dst"
    fi
    cd "$dst"
    scripts/config -e BLOCK -e PCI -e PCI_MSI -e PCI_HOST_GENERIC -e BLK_DEV_NVME -d DEVMEM
    make olddefconfig
    for opt in PCI_HOST_GENERIC BLK_DEV_NVME ARM_GIC_V2M PCI_MSI; do
        grep -qx "CONFIG_$opt=y" .config || { echo "missing $opt"; exit 1; }
    done
    make -j"$(nproc)" Image
done
