#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$here/../../.." && pwd)
. "$REPO/scripts/lib/work-paths.sh"
test -s "$ESHINE_LINUX_IMAGE" || { echo 'Build the Linux Image first (scripts/build/build-linux.sh)' >&2; exit 1; }
mkdir -p "$ESHINE_TMP_DIR"
tmp=$(mktemp -d "$ESHINE_TMP_DIR/qemu-io.XXXXXXXX")
trap 'rm -rf -- "$tmp"' EXIT
"$ESHINE_QEMU" --version
"${CROSS}gcc" -static -O2 -Wall -Wextra -Werror "$here/init.c" -o "$tmp/init"
(cd "$tmp"; mkdir dev sys proc; printf '%s\n' init dev sys proc | cpio -o -H newc > initrd)
timeout 90 "$ESHINE_QEMU" -machine virt,gic-version=3,its=on,iommu=smmuv3 \
    -accel tcg -cpu max -m 512M -nodefaults -display none -serial stdio -no-reboot \
    -device nvme,serial=probeA,addr=02.0 -device nvme,serial=probeB,addr=03.0 \
    -kernel "$ESHINE_LINUX_IMAGE" -initrd "$tmp/initrd" \
    -append 'console=ttyAMA0 panic=1 vfio-pci.ids=1b36:0010' 2>&1 | tee "$tmp/log"
# Linux 6.6 prints four event words. Require exactly the two translation
# faults, first from B (SID 0x18), then A (SID 0x10) after revocation.
tr -d '\r' < "$tmp/log" | awk '
    /arm-smmu-v3 .*event 0x/ {
        if (word || !/event 0x10 received:/) bad = 1
        faults++
        word = 1
        next
    }
    word && /arm-smmu-v3 .*:[[:space:]]+0x/ {
        sid = faults == 1 ? "18" : "10"
        if (word == 1 && $NF != "0x000000" sid "00000010") bad = 1
        if (word == 3 && $NF != "0x0000000000200ffc") bad = 1
        if (++word == 5) word = 0
    }
    /Kernel panic|BUG:|WARNING:|^FAIL / { bad = 1 }
    /^PASS SMMUv3\/ITS$/ { passed++ }
    /reboot: Power down/ { off = 1 }
    END {
        if (bad || faults != 2 || word || passed != 1 || !off) {
            print "FAIL: expected clean shutdown, two attributed DMA faults and guest success" > "/dev/stderr"
            exit 1
        }
        print "PASS: DMA isolation, revocation, ITS MSI-X routing and NVMe controller reset"
    }'
