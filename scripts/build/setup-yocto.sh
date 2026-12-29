#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
set -e
REPO="$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd)"
. "$REPO/scripts/build/yocto-common.sh"

checkout_layer() {
    local dir=$1 url=$2 rev=$3
    if [[ ! -e "$dir/.git" ]]; then
        local tmp
        tmp=$(mktemp -d "$ESHINE_WORK/layer.XXXXXX")
        git init -q "$tmp"
        if ! git -C "$tmp" fetch --depth=1 "$url" "$rev"; then
            [[ -n ${ESHINE_PROXY:-} ]] || exit 1
            git -C "$tmp" -c http.proxy="$ESHINE_PROXY" fetch --depth=1 "$url" "$rev"
        fi
        git -C "$tmp" checkout -q --detach FETCH_HEAD
        mv -T "$tmp" "$dir"
    fi
    check_revision "$dir" "$rev"
}
checkout_layer "$ESHINE_POKY_DIR" https://git.yoctoproject.org/poky.git "$POKY_REV"
layers="$ESHINE_POKY_DIR/meta $REPO/meta-eshine"
if (( dev )); then
    checkout_layer "$OE" https://github.com/openembedded/meta-openembedded.git "$OE_REV"
    layers+=" $OE/meta-oe"
fi
mkdir -p "$BUILD/conf"
if [[ ! -e "$BUILD/conf/bblayers.conf" ]]; then
    cat > "$BUILD/conf/bblayers.conf" <<CONF
LCONF_VERSION = "7"
BBPATH = "\${TOPDIR}"
BBFILES ?= ""
BBLAYERS = "$layers"
BBLAYERS_CONF_VERSION = "2"
CONF
fi
if [[ ! -e "$BUILD/conf/local.conf" ]]; then
    cat > "$BUILD/conf/local.conf" <<CONF
MACHINE = "eshine-qemu-a57-type1"
ESHINE_SOURCE_DIR = "$ESHINE_WORK/yocto-source"
ESHINE_DEV = "$dev"
DL_DIR = "$BUILD/downloads"
SSTATE_DIR = "$BUILD/sstate"
TMPDIR = "$BUILD/tmp"
BB_NUMBER_THREADS = "8"
CONF
    if (( dev )); then
        echo 'PREFERRED_PROVIDER_virtual/kernel = "linux-dummy"' >> "$BUILD/conf/local.conf"
    else
        echo 'INCOMPATIBLE_LICENSE = "GPL-3.0* LGPL-3.0* AGPL-3.0*"' >> "$BUILD/conf/local.conf"
    fi
fi
"$REPO/scripts/release/archive-source.sh"
echo "Ready: scripts/build/yocto-build.sh ${1:-release}"
