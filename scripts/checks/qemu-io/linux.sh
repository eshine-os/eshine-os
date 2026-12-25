#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
set -euo pipefail
cd "$(dirname "$0")/../../.."
REPO=$PWD
. scripts/lib/work-paths.sh
out=build/qemu_virt/io-linux
make -s -j4 BOARD=qemu_virt ESHINE_PROFILE=8c4g ESHINE_IO_LINUX=1 all
run=$(mktemp -d "$ESHINE_WORK/io-linux/run.XXXXXXXX")
echo "$run"
{
    read -ra machine
    read -ra loads
    read -ra limits
} < "$out/resources/8c4g/qemu.args"
initrd=$ESHINE_LINUX_DIR/full.cpio
files=("$out/rtos.bin" "$ESHINE_WORK/io-linux/linux-6.6-rt15/arch/arm64/boot/Image" "$initrd"
       "$ESHINE_WORK/io-linux/linux-6.6/arch/arm64/boot/Image" "$initrd")
args=()
for i in "${!files[@]}"; do
    size=$(wc -c < "${files[i]}")
    ((size && size <= limits[i]))
    args+=(-device "loader,file=${files[i]},addr=${loads[i]},force-raw=on")
done
for i in 1 2; do
    truncate -s 32M "$run/d$i"
    throttle=
    if ((i == 1)); then
        throttle=,throttling.bps-read=32768
    fi
    args+=(-drive "file=$run/d$i,format=raw,if=none,id=d$i$throttle"
           -device "nvme,drive=d$i,serial=domain$i,addr=$((i+1)).0,msix-exclusive-bar=on")
done
"$ESHINE_QEMU" --version
printf '%s\n' smmuv3_translate_success gicv3_its_translation_write pci_nvme_pci_reset \
    pci_cfg_write pci_nvme_read pci_nvme_rw_cb pci_nvme_mmio_stopped > "$run/events"
python3 scripts/checks/qemu-io/linux.py "$run" "$ESHINE_QEMU" \
    -trace "events=$run/events,file=$run/trace" \
    -M virt,virtualization=on,gic-version=3,its=on,iommu=smmuv3,highmem-ecam=off \
    -global arm-smmuv3.stage=2 -accel tcg "${machine[@]}" -nodefaults -display none \
    -kernel "$out/eshine.elf" "${args[@]}"
