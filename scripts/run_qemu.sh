#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
set -euo pipefail
D="$(cd "$(dirname "$0")/.." && pwd)"
. "$D/scripts/env.sh"
profile=${ESHINE_PROFILE:-4c}
build="$D/build/qemu_virt"
case "$profile" in
  4c) images="$D" ;;
  8c|12c8g) build="$build/$profile"; images="$build" ;;
  *) echo "Unsupported profile: $profile" >&2; exit 1 ;;
esac
IMG="$ESHINE_LINUX_IMAGE"
INITRD="$ESHINE_INITRAMFS"
QEMU="${ESHINE_QEMU:-qemu-system-aarch64}"
{
  read -r -a MACHINE
  read -r RTOS_PA GUEST_PA IMAGE_PA INITRD_PA
  read -r -a LIMITS
} < "$build/resources/$profile/qemu.args"
files=("$images/rtos.bin" "$images/guest2.bin" "$IMG" "$INITRD")
for i in "${!files[@]}"; do
  file=${files[i]}
  if (( i >= 2 )) && [[ ! -f $file ]]; then continue; fi
  size=$(wc -c < "$file")
  (( size > 0 && size <= LIMITS[i] )) || {
    echo "$file: $size bytes outside loader limit ${LIMITS[i]}" >&2
    exit 1
  }
done
EXTRA=()
if [ -f "$IMG" ]; then
  EXTRA+=(-device "loader,file=$IMG,addr=$IMAGE_PA,force-raw=on")
else
  echo "WARNING: Linux Image absent: $IMG" >&2
  echo "         vm2 will refuse to start; run scripts/bootstrap.sh --fetch" >&2
  echo "         (or --adopt --from ...), then restart make run." >&2
fi
if [ -f "$INITRD" ]; then
  EXTRA+=(-device "loader,file=$INITRD,addr=$INITRD_PA,force-raw=on")
else
  echo "WARNING: initramfs absent: $INITRD (vm2 userland will not boot)" >&2
fi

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
  -device loader,file="$images/rtos.bin",addr="$RTOS_PA",force-raw=on \
  -device loader,file="$images/guest2.bin",addr="$GUEST_PA",force-raw=on \
  "${EXTRA[@]}" \
  "$@"
