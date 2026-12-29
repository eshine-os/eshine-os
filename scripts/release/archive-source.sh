#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
set -eo pipefail
REPO="$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd)"
cd "$REPO"
PV=$(sed -n 's/^PV = "\(.*\)"/\1/p' meta-eshine/recipes-eshine/eshine-version.inc)
[[ "$PV" =~ ^[0-9]+[.][0-9]+$ && "$PV" == "$(cut -d- -f1 VERSION)" ]] || exit 1
commit=$(git rev-parse HEAD)
dir=${ESHINE_SOURCE_DIR:-${ESHINE_WORK:-$REPO/.work}/yocto-source}
archive="$dir/eshine-os-$PV.tar.gz"
pack() { git archive --format=tar.gz --prefix="eshine-os-$PV/" "$commit"; }
if [[ ${1:-} == --check ]]; then
    [[ $(cat "$archive.commit") == "$commit" ]] &&
        [[ $(sha256sum < "$archive") == "$(cat "$archive.sha256")" ]] &&
        pack | cmp -s - "$archive" || {
            echo "Stale Yocto archive; run scripts/build/yocto-build.sh" >&2
            exit 1
        }
    exit 0
fi
mkdir -p "$dir"
tmp=$(mktemp "$dir/.source.XXXXXX")
trap 'rm -f "$tmp"' EXIT
pack > "$tmp"
sha256sum < "$tmp" > "$archive.sha256"
echo "$commit" > "$archive.commit"
mv "$tmp" "$archive"
echo "Source: $archive ($commit)"
