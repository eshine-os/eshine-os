#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
set -euo pipefail
cd "$(dirname "$0")/../../.."
REPO=$PWD
. scripts/lib/work-paths.sh
out=build/qemu_virt/io-wrap
mkdir -p "$ESHINE_LOG_DIR"
log=$(mktemp -d "$ESHINE_LOG_DIR/${out##*/}.XXXXXXXX")
echo "Logs: $log"
make -j4 BOARD=qemu_virt ESHINE_PROFILE=8c4g ESHINE_IO_TEST=1 ESHINE_IO_WRAP=1 "$out/eshine.elf"
"${CROSS}gcc" -ffreestanding -nostdlib -static -O2 -mgeneral-regs-only -fno-stack-protector -Wall -Wextra -Werror \
    -Wl,--build-id=none,-Ttext=0x40000000,-e,start scripts/checks/qemu-io/guest.c -o "$out/guest.elf"
"${CROSS}objcopy" -O binary -j .text "$out/guest.elf" "$out/guest.bin"
"$ESHINE_QEMU" --version | tee "$log/version"
grep -Fq 'version 11.2.0' "$log/version"
# Reject absent MMIO windows before the fixed-platform EL2 image probes them.
machine=virt,virtualization=on,gic-version=3,its=on,iommu=smmuv3,highmem-ecam=off
opts=(-global arm-smmuv3.stage=2 -accel tcg -cpu max -m 4G -smp 8 -nodefaults -display none)
dtb="$out/virt.dtb"
"$ESHINE_QEMU" -M "$machine,dumpdtb=$dtb" "${opts[@]}"
window() {
    [[ $(fdtget -t x "$dtb" "$1" reg) == "$2" ]] || {
        echo "Missing or incompatible QEMU window $1" >&2
        exit 1
    }
}
window /smmuv3@9050000 '0 9050000 0 20000'
window /intc@8000000/its@8080000 '0 8080000 0 20000'
window /pcie@10000000 '0 3f000000 0 1000000'
(( $(wc -c < "$out/guest.bin") <= 4096 ))
# Check the model's actual translations and interrupt sources independently
# of the guest completion status and EL2 event queue.
: > "$log/trace"
printf '%s\n' smmuv3_translate_success gicv3_its_translation_write pci_cfg_write pci_nvme_pci_reset > "$log/events"
timeout 20 "$ESHINE_QEMU" -trace "events=$log/events,file=$log/trace" -M "$machine" "${opts[@]}" \
    -serial stdio -no-reboot -kernel "$out/eshine.elf" \
    -device loader,file="$out/guest.bin",addr=0x80000000,force-raw=on \
    -device loader,file="$out/guest.bin",addr=0xc0000000,force-raw=on \
    -device nvme,serial=probeA,addr=02.0,msix-exclusive-bar=on \
    -device nvme,serial=probeB,addr=03.0,msix-exclusive-bar=on | tee "$log/serial.log"
grep -q 'EL2 IO WRAP PASS' "$log/serial.log"
grep -q 'EL2 IO PASS' "$log/serial.log"
