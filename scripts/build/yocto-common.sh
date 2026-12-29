# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
. "$REPO/scripts/lib/work-paths.sh"
POKY_REV=682da15addebe9292c26e9d0f3877fd2712fa7b5
OE_REV=4cfdccb464215941c86909ed2539908d6e264adb
OE="$ESHINE_WORK/meta-openembedded"
BUILD="$ESHINE_YOCTO_BUILD"
target=eshine-image
dev=0
case ${1:-release} in
    release) ;;
    rtos) target=eshine-rtos ;;
    dev) dev=1; target=eshine-image-dev; BUILD="$BUILD-dev" ;;
    *) echo "usage: $0 [release|rtos|dev]" >&2; exit 2 ;;
esac
check_revision() {
    if [[ $(git -C "$1" rev-parse HEAD) != "$2" ]]; then
        echo "Expected $1 at $2; existing checkout left intact" >&2
        exit 2
    fi
}
