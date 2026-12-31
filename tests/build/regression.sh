#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
# Exercise the committed source distribution without local toolchains or caches.
set -euo pipefail
cd "$(dirname "$0")/../.."
bash tests/build/bootstrap-stamps.sh
bash tests/build/fetch-artifact.sh
work=${ESHINE_WORK:-$PWD/.work}
mkdir -p "$work/tmp"
tmp=$(mktemp -d "$(realpath "$work/tmp")/build-test-XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
git archive HEAD | tar -x -C "$tmp"
cd "$tmp"
export ESHINE_WORK="$tmp/.work"
unset ESHINE_MUSL_DIR MUSL_BUILD_DIR ESHINE_LINUX_DIR ESHINE_INITRAMFS
# The archive fixture checks the four-core prebuilt DTBs and root-level images.
export ESHINE_PROFILE=4c
build() { make -s -j4 "$@"; }
reject() {
    local reason=$1
    shift
    if "$@" >failure.log 2>&1; then
        echo "unexpected success: $*" >&2
        exit 1
    fi
    grep -F "$reason" failure.log || { cat failure.log >&2; exit 1; }
}

# Simulate a checkout where user sources are newer than bundled binaries.
sha256sum tools/ramfs/bin/* > shipped.sha256
touch userland/demos/*.c userland/linker.lds
build DTC=
sha256sum -c shipped.sha256
cp eshine.elf original.elf
ramfs=build/qemu_virt/4c/ramfs.cpio
cp "$ramfs" original.cpio
snapshot() {
    find build -type f -printf '%p %T@\n' | sort
    stat -c '%n %y' *.elf *.bin "$ramfs"
}
snapshot > before
build DTC=
snapshot > after
diff -u before after
# An assembly flag change must invalidate cached objects. A link-only
# change must leave them untouched.
obj=build/qemu_virt/4c/hypervisor/arch/arm64/start.o
touch -r "$obj" object.time
build ASFLAGS="-mgeneral-regs-only -march=armv8-a -g" "$obj"
test "$obj" -nt object.time
build DTC=
touch -r "$obj" object.time
build DTC= LDFLAGS="-nostdlib -Wl,--build-id=none -T linker.ld -Wl,-Map=link.map"
test -s link.map
test ! "$obj" -nt object.time
build DTC=
make -n verify-all > plan
grep -F 'gate_suite.py --strict-artifacts --suite all' plan || {
    echo 'verify-all must run the full suite with strict artifact checks' >&2
    cat plan >&2
    exit 1
}

# Verify both the no-compiler fallback and actual source/binary correspondence.
echo '// drift' >> tools/dtb/eshine-vm.dts
reject 'eshine-vm.dts: FAILED' build DTC=
sed -i '$d' tools/dtb/eshine-vm.dts
build BOARD=rk3588
cmp build/rk3588/4c/eshine.elf eshine.elf
build
cmp original.elf eshine.elf
# A plain build must produce the default dual Linux layout without touching 4c.
(unset ESHINE_PROFILE; build)
test -s build/qemu_virt/8c4g/eshine.elf
test -s build/qemu_virt/8c4g/eshine-vm1.dtb
test -s build/qemu_virt/8c4g/eshine-linux.dtb
# The optional Linux PCI fixture must leave the default images intact.
cp build/qemu_virt/8c4g/eshine.elf dual.elf
build ESHINE_PROFILE=8c4g ESHINE_IO_LINUX=1
test -s build/qemu_virt/io-linux/eshine.elf
cmp dual.elf build/qemu_virt/8c4g/eshine.elf
reject 'ESHINE_IO_LINUX requires standalone' build ESHINE_IO_LINUX=1
reject 'ESHINE_IO_LINUX requires standalone' build ESHINE_PROFILE=8c4g ESHINE_IO_LINUX=1 ESHINE_IO_TEST=1
cmp original.elf eshine.elf
reject '8c4g requires BOARD=qemu_virt' build BOARD=rk3588 ESHINE_PROFILE=8c4g
build ESHINE_PROFILE=8c
test -f build/qemu_virt/8c/eshine.elf
cmp original.elf eshine.elf
reject '8c requires BOARD=qemu_virt' build BOARD=rk3588 ESHINE_PROFILE=8c
build ESHINE_PROFILE=12c8g
test -f build/qemu_virt/12c8g/eshine.elf
cmp original.elf eshine.elf
reject '12c8g requires BOARD=qemu_virt' build BOARD=rk3588 ESHINE_PROFILE=12c8g
make -s host-test
for tree in eshine-vm eshine-vm1 eshine-linux; do
    cmp "build/qemu_virt/4c/$tree.dtb" "tools/dtb/$tree.dtb"
done
sha256sum -c tools/dtb/dtb.sha256

# Test changes with identical timestamps and switching back from release mode.
extra=tools/ramfs/etc/extra
echo first > "$extra"
build "$ramfs"
cpio -i --quiet --to-stdout etc/extra < "$ramfs" | cmp - "$extra"
echo second > "$extra"
touch -r "$ramfs" "$extra"
build "$ramfs"
cpio -i --quiet --to-stdout etc/extra < "$ramfs" | cmp - "$extra"
build RAMFS_ALLOWLIST=tools/ramfs-release.allowlist "$ramfs"
cmp original.cpio build/qemu_virt/8c4g/ramfs.cpio
cpio -t --quiet < "$ramfs" | LC_ALL=C sort | \
    diff -u <(grep -Ev '^[[:space:]]*(#|$)' tools/ramfs-release.allowlist | LC_ALL=C sort) -
build "$ramfs"
cpio -i --quiet --to-stdout etc/extra < "$ramfs" | cmp - "$extra"
rm "$extra"
build "$ramfs"
cmp original.cpio "$ramfs"
echo 'raise RuntimeError("encoder changed")' >> tools/image/cpio_newc.py
reject 'RuntimeError: encoder changed' build "$ramfs"
sed -i '$d' tools/image/cpio_newc.py

# A valid base slot must not satisfy the UDP-specific check.
reject 'missing bin/udpdemo' bash scripts/build/build-initramfs.sh
mkdir -p fixture/bin fixture/etc
for f in init bin/busybox bin/hello etc/motd; do echo test > "fixture/$f"; done
python3 tools/image/check_initramfs.py --emit-init > fixture/init
ln -s busybox fixture/bin/sh
ln -s busybox fixture/bin/mount
python3 tools/image/mkinitcpio.py fixture --size 8388608 --dev console:5:1 --dev dev/null:1:3 --dev dev/mem:1:1 > slot.cpio
python3 tools/image/check_initramfs.py slot.cpio
reject 'missing or duplicate bin/udpdemo' python3 tools/image/check_initramfs.py slot.cpio --udp
# Only the manifest consumer and RTOS admin object depend on the case lists.
ctl=tools/ramfs/bin/rtctl
runner=tools/ramfs/bin/rttest
admin=build/qemu_virt/4c/rtos/user/rt_admin.o
build "$ctl" "$runner" "$admin"
for input in common/{managed_tests,shell_demos}.def; do
    touch -r "$ctl" ctl.time
    touch "$input"
    build "$ctl" "$runner" "$admin"
    test "$runner" -nt "$input" && test "$admin" -nt "$input" || exit 1
    test ! "$ctl" -nt ctl.time
done
for input in userland/start.S userland/include/{rt-tool,rt-args}.h common/rt_tool_abi.h; do
    touch "$input"
    build "$ctl" "$runner"
    test "$ctl" -nt "$input"
    test "$runner" -nt "$input"
done
sha256sum -c shipped.sha256
# Each clean must preserve sibling builds, root copies and shared tools.
reject 'ESHINE_IO_WRAP requires ESHINE_IO_TEST=1' build ESHINE_PROFILE=8c4g ESHINE_IO_WRAP=1 clean
cmp dual.elf build/qemu_virt/8c4g/eshine.elf
for variant in io-test io-wrap io-linux; do
    case "$variant" in
        io-test) opts=(ESHINE_IO_TEST=1) ;;
        io-wrap) opts=(ESHINE_IO_TEST=1 ESHINE_IO_WRAP=1) ;;
        io-linux) opts=(ESHINE_IO_LINUX=1) ;;
    esac
    mkdir -p "build/qemu_virt/$variant"
    touch "build/qemu_virt/$variant/orphan.o"
    build ESHINE_PROFILE=8c4g DTC= "${opts[@]}" clean
    test ! -e "build/qemu_virt/$variant"
    cmp dual.elf build/qemu_virt/8c4g/eshine.elf
done
echo 'invalid dependency' > build/rk3588/4c/guest/vm1/main.d
build BOARD=rk3588 clean
test ! -e build/rk3588/4c
test -s "$ramfs"
reject 'run clean separately' build clean all
build clean
test ! -e build/qemu_virt/4c
test -s tools/ramfs/bin/rtctl
cmp original.elf eshine.elf
cmp dual.elf build/qemu_virt/8c4g/eshine.elf
# Cleanup spans profiles and must ignore stale dependency files.
mkdir -p build/qemu_virt/io-linux build/rk3588 .work/host-test .work/host-cov .work/cache
touch .work/host-cov/unit tools/ramfs/bin/udpdemo .work/cache/keep .work/host-test/unit rtos.bin.123 tools/ramfs/bin/busybox
echo 'invalid dependency' > build/qemu_virt/guest2.d
for pass in 1 2; do
    build ESHINE_PROFILE=8c4g DTC= distclean
    for path in build eshine.elf guest2.bin rtos.bin rtos.bin.123 rtos/ramfs.cpio \
                tools/ramfs/bin/{busybox,rtctl,rttest,udpdemo} .work/host-test .work/host-cov; do
        test ! -e "$path"
    done
    test -f .work/cache/keep
    sha256sum -c shipped.sha256
done
echo 'build regression: PASS'
