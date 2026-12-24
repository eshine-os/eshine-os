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
files=("$board/eshine.elf" "$board/eshine-rk3588.dtb" "$board/rtos.bin" "$board/guest2.bin" "$@")
names=(eshine.elf eshine-rk3588.dtb rtos.bin guest2.bin Image initrd)
# Keep guest DTB slots and the Linux initrd window clear.
{
    read -r entry
    read -r rtos guest image initrd
    read -r -a sizes
} < "$board/resources/4c/rk3588.args"
(( ${#sizes[@]} == 4 )) || exit 1
limits=(0 0 "${sizes[@]}")
for i in "${!files[@]}"; do
    file=${files[i]}
    [[ -f $file && -s $file ]] || { echo "missing ${names[i]}" >&2; exit 1; }
    size=$(wc -c < "$file")
    (( !limits[i] || size <= limits[i] )) || { echo "oversize ${names[i]}" >&2; exit 1; }
done
manifest() {
    echo "bootelf -p eshine.elf (stage ELF outside destination segments, entry $entry)"
    echo "rtos.bin $rtos"
    echo "guest2.bin $guest"
    if (( ${#files[@]} == 6 )); then
        echo "Image $image"
        echo "initrd $initrd (zero-fill to $((sizes[3] / 1048576)) MiB)"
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
if (( ${#files[@]} == 6 )); then truncate -s "${sizes[3]}" "$out/initrd"; fi
manifest > "$out/load.txt"
(cd "$out" && sha256sum -- * > SHA256SUMS)
trap - EXIT
echo "$out"
