#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
set -e
REPO="$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd)"
. "$REPO/scripts/build/yocto-common.sh"
check_revision "$ESHINE_POKY_DIR" "$POKY_REV"
if (( dev )); then check_revision "$OE" "$OE_REV"; fi
[[ -f "$BUILD/conf/local.conf" && -f "$BUILD/conf/bblayers.conf" ]] || {
    echo "Run scripts/build/setup-yocto.sh ${1:-release}" >&2; exit 2; }
"$REPO/scripts/release/archive-source.sh"
. "$ESHINE_POKY_DIR/oe-init-build-env" "$BUILD" >/dev/null
state=$(bitbake -e "$target")
getvar() { sed -n "s/^$1=\"\(.*\)\"/\1/p" <<< "$state"; }
deploy=$(getvar DEPLOY_DIR_IMAGE)
[[ -n "$deploy" && $(getvar MACHINE) == eshine-qemu-a57-type1 &&
   $(getvar ESHINE_DEV) == "$dev" && $(getvar ESHINE_REPO) == "$REPO/meta-eshine/.." ]] || {
    echo "Unexpected Yocto configuration in $BUILD" >&2; exit 2; }
if (( ! dev )); then
    excluded=" $(getvar INCOMPATIBLE_LICENSE) "
    for pattern in 'GPL-3.0*' 'LGPL-3.0*' 'AGPL-3.0*'; do
        [[ "$excluded" == *" $pattern "* ]] || {
            echo "Missing effective INCOMPATIBLE_LICENSE: $pattern" >&2; exit 2; }
    done
fi
image_link=$(getvar IMAGE_LINK_NAME)
unset state
bitbake "$target" || exit $?
[[ -s "$deploy/rtos.bin" ]]
echo "DEPLOY=$deploy"
case "$target" in
    eshine-image)
        img="$deploy/eshine-image"
        [[ -x "$img/run.sh" && -s "$img/manifest.json" && -s "$img/boot/eshine.elf" ]]
        echo "IMAGE=$img" ;;
    eshine-image-dev)
        [[ -s "$deploy/$image_link.tar.bz2" ]]
        tar -xOf "$deploy/$image_link.tar.bz2" ./etc/eshine/dev-sbom.json |
            python3 -c 'import json, sys
doc = json.load(sys.stdin)
if doc["profile"] != "dev-opt-in" or not doc["packages"]:
    raise SystemExit("missing installed package inventory")'
        echo "DEV_IMAGE=$deploy/$image_link.tar.bz2" ;;
esac
