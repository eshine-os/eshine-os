#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
# Stage files for a U-Boot loader with ATF already providing PSCI.
set -euo pipefail
REPO="$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd)"
. "$REPO/scripts/lib/work-paths.sh"
cd "$REPO"
case "${1:---dry-run}" in
    --dry-run|--pack) mode=${1:---dry-run} ;;
    *) echo "usage: $0 [--dry-run|--pack] [Image initrd]" >&2; exit 2 ;;
esac
if (( $# )); then shift; fi
if (( $# != 0 && $# != 2 )); then
    echo "supply both Image and initrd or neither" >&2
    exit 2
fi
board=build/rk3588
files=("$board/eshine.elf" "$board/eshine-rk3588.dtb" rtos.bin guest2.bin "$@")
names=(eshine.elf eshine-rk3588.dtb rtos.bin guest2.bin Image initrd)
# Keep guest DTB slots and the Linux initrd window clear.
limits=(0 0 0xf00000 0xf00000 0x3f80000 0x800000)
for i in "${!files[@]}"; do
    file=${files[i]}
    [[ -f $file && -s $file ]] || { echo "missing ${names[i]}" >&2; exit 1; }
    size=$(wc -c < "$file")
    (( !limits[i] || size <= limits[i] )) || { echo "oversize ${names[i]}" >&2; exit 1; }
done
manifest() {
    echo 'bootelf -p eshine.elf (stage ELF outside destination segments, entry 0x40200000)'
    echo 'rtos.bin 0x50000000'
    echo 'guest2.bin 0x51000000'
    if (( ${#files[@]} == 6 )); then
        echo 'Image 0x58080000'
        echo 'initrd 0x5c000000 (zero-fill to 8 MiB)'
    fi
}
manifest
[[ $mode == --pack ]] || exit 0
mkdir -p -- "$ESHINE_WORK"
out=$(mktemp -d -- "$ESHINE_WORK/rk3588-boot.XXXXXXXX")
trap 'rm -rf -- "$out"' EXIT
for i in "${!files[@]}"; do
    cp -- "${files[i]}" "$out/${names[i]}"
done
if (( ${#files[@]} == 6 )); then truncate -s 8M "$out/initrd"; fi
manifest > "$out/load.txt"
(cd "$out" && sha256sum -- * > SHA256SUMS)
trap - EXIT
echo "$out"
