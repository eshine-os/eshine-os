#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
set -e
REPO="$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd)"
. "$REPO/scripts/lib/work-paths.sh"
Poky="$ESHINE_POKY_DIR"
BUILD="$ESHINE_YOCTO_BUILD"
PROXY="${ESHINE_PROXY:-}"

if [ ! -d "$Poky/bitbake" ]; then
    echo "== 克隆 poky(scarthgap)到 $Poky =="
    if ! git clone --depth 1 -b scarthgap \
        https://git.yoctoproject.org/poky.git "$Poky" 2>/dev/null; then
        if [ -z "$PROXY" ]; then
            echo "ERROR: poky clone failed; set ESHINE_PROXY to retry via proxy" >&2
            exit 1
        fi
        git -c http.proxy="$PROXY" clone --depth 1 -b scarthgap \
            https://git.yoctoproject.org/poky.git "$Poky"
    fi
fi

mkdir -p "$BUILD/conf"
cat > "$BUILD/conf/bblayers.conf" <<EOF
LCONF_VERSION = "7"
BBPATH = "\${TOPDIR}"
BBFILES ?= ""
BBLAYERS ?= " \\
  $Poky/meta \\
  $REPO/meta-eshine \\
  "
BBLAYERS_CONF_VERSION = "2"
EOF
cat > "$BUILD/conf/local.conf" <<EOF
MACHINE = "eshine-qemu-a57-type1"
DL_DIR = "$BUILD/downloads"
SSTATE_DIR = "$BUILD/sstate"
TMPDIR = "$BUILD/tmp"
BB_NUMBER_THREADS = "8"
# Exclude GPLv3/LGPLv3/AGPLv3 recipes (avoids GPLv3 Installation Information obligations; product compliance evaluated separately)
INCOMPATIBLE_LICENSE = "GPL-3.0* LGPL-3.0* AGPL-3.0*"
EOF

"$REPO/scripts/release/archive-source.sh"

echo "== 就绪: cd $BUILD && source $Poky/oe-init-build-env && bitbake eshine-rtos =="
