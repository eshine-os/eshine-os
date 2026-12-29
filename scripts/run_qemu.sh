#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
set -euo pipefail
D="$(cd "$(dirname "$0")/.." && pwd)"
initrd_override=${ESHINE_INITRAMFS:-}
. "$D/scripts/env.sh"
profile=${ESHINE_PROFILE:-8c4g}
build="$D/build/qemu_virt"
case "$profile" in
  4c) build="$build/$profile"; images="$D" ;;
  8c|8c1g|8c4g|12c8g) build="$build/$profile"; images="$build" ;;
  *) echo "Unsupported profile: $profile" >&2; exit 1 ;;
esac
IMG="$ESHINE_LINUX_IMAGE"
VM1_IMG="$IMG"
if [[ $profile == 8c4g ]]; then
  VM1_IMG="$ESHINE_LINUX_DIR/linux-6.6-rt15/arch/arm64/boot/Image"
fi
INITRD="$ESHINE_INITRAMFS"
if [[ $profile == 8c4g && -z $initrd_override ]]; then
  INITRD="$ESHINE_LINUX_DIR/full.cpio"
fi
QEMU="${ESHINE_QEMU:-qemu-system-aarch64}"
{
  read -r -a MACHINE
  read -r -a LOADS
  read -r -a LIMITS
} < "$build/resources/qemu.args"
files=("$images/rtos.bin")
if (( ${#LOADS[@]} == 5 )); then
  files+=("${ESHINE_VM1_LINUX_IMAGE:-$VM1_IMG}" "${ESHINE_VM1_INITRAMFS:-$INITRD}")
else
  files+=("$images/guest2.bin")
fi
files+=("$IMG" "$INITRD")
EXTRA=()
for i in "${!files[@]}"; do
  file=${files[i]}
  if [[ ${#LOADS[@]} == 4 && $i -ge 2 && ! -f $file ]]; then
    echo "WARNING: missing $file for vm2, run scripts/bootstrap.sh --fetch" >&2
    continue
  fi
  EXTRA+=(-device "loader,file=$file,addr=${LOADS[i]},force-raw=on")
  size=$(wc -c < "$file")
  (( size > 0 && size <= LIMITS[i] )) || {
    echo "$file: $size bytes outside loader limit ${LIMITS[i]}" >&2
    exit 1
  }
done

# Optional legacy transports. The disk must already contain the reserved range.
IO=()
if [ -n "${ESHINE_VM2_DISK:-}" ]; then
  IO+=(-drive "if=none,id=vm2disk,format=raw,cache=writethrough,file=$ESHINE_VM2_DISK"
       -device virtio-blk-device,drive=vm2disk)
fi
if [ "${ESHINE_VM2_EXTNET:-0}" = 1 ]; then
  IO+=(-netdev user,id=vm2wan -device virtio-net-device,netdev=vm2wan,mac=52:54:00:12:34:56)
fi
exec "$QEMU" -nic none -global virtio-mmio.force-legacy=true "${IO[@]}" \
  -M virt,virtualization=on,gic-version=3 \
  "${MACHINE[@]}" -nographic \
  -kernel "$images/eshine.elf" \
  "${EXTRA[@]}" \
  "$@"
