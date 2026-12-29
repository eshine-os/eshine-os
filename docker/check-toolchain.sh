#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
set -eu
manifest=${1:?expected manifest path}
pin_of() {
    awk -v name="$1" '$1 == "-" && $2 == "name:" {found = ($3 == name)}
        found && $1 == "version:" {print $2; exit}' "$manifest"
}
check() {
    expected=$(pin_of "$1")
    if [ -z "$expected" ] || [ "$expected" != "$2" ]; then
        echo "$1: expected $expected, found $2; rebuild the toolchain image" >&2
        exit 1
    fi
}
GCC_PIN=$(aarch64-linux-gnu-gcc -dumpfullversion)
check gcc "$GCC_PIN"
check binutils "$(aarch64-linux-gnu-ld --version | awk 'NR == 1 {print $NF}')"
test -x /opt/qemu/lib/ld-linux.so || { echo "missing private QEMU loader" >&2; exit 1; }
check qemu "$(qemu-system-aarch64 --version | awk 'NR == 1 {print $4}')"
machines=$(qemu-system-aarch64 -machine help)
printf '%s\n' "$machines" | grep -q '^virt[[:space:]]'
