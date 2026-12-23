#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
# Package HEAD so uncommitted changes cannot affect the Yocto build.
set -e
REPO="$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd)"
LAYER="$REPO/meta-eshine/recipes-eshine/eshine-rtos/files"
PV="$(sed -n 's/^PV *= *"\(.*\)".*/\1/p' "$REPO/meta-eshine/recipes-eshine/eshine-version.inc")"
[[ "$PV" =~ ^[0-9]+[.][0-9]+$ ]] || { echo "invalid Yocto PV: $PV" >&2; exit 1; }

mkdir -p "$LAYER"
git -C "$REPO" archive --format=tar.gz --prefix="eshine-os-${PV}/" \
    -o "$LAYER/eshine-os-${PV}.tar.gz" HEAD
echo "== 源归档: $LAYER/eshine-os-${PV}.tar.gz ($(git -C "$REPO" rev-parse --short HEAD))"
