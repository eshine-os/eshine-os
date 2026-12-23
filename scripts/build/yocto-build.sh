#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
# Query BitBake for DEPLOY_DIR_IMAGE because the path depends on TCLIBC.
set -e
REPO="$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd)"
. "$REPO/scripts/lib/work-paths.sh"
Poky="$ESHINE_POKY_DIR"
BUILD="$ESHINE_YOCTO_BUILD"

if [ ! -d "$Poky/bitbake" ] || [ ! -f "$BUILD/conf/local.conf" ]; then
    echo "setup first: $REPO/scripts/build/setup-yocto.sh" >&2
    exit 2
fi

# Verify effective INCOMPATIBLE_LICENSE guardrail in reused local.conf
python3 - "$BUILD/conf/local.conf" <<'PYEOF'
import re, sys
path = sys.argv[1]
txt = open(path, encoding="utf-8").read()
vals = []
for ln in txt.splitlines():
    s = ln.strip()
    if not s or s.startswith("#"):
        continue
    m = re.match(r'^INCOMPATIBLE_LICENSE\s*[?:+]?=\s*"([^"]*)"', s)
    if m:
        vals.extend(m.group(1).split())
missing = [p for p in ("GPL-3.0*", "LGPL-3.0*", "AGPL-3.0*") if p not in vals]
if missing:
    sys.stderr.write(
        "ERROR: %s missing INCOMPATIBLE_LICENSE families: %s "
        "(re-run scripts/build/setup-yocto.sh or update local.conf)\n"
        % (path, ", ".join(missing))
    )
    sys.exit(2)
PYEOF

# Refresh the source archive so BitBake sees changes to HEAD.
bash "$REPO/scripts/release/archive-source.sh" > /dev/null

cd "$BUILD"
. "$Poky/oe-init-build-env" "$BUILD" > /dev/null 2>&1

bitbake eshine-rtos > /dev/null
DEPLOY="$(bitbake -e eshine-rtos | sed -n 's/^DEPLOYDIR="\(.*\)"/\1/p')"
if [ -z "$DEPLOY" ] || [ ! -f "$DEPLOY/rtos.bin" ]; then
    echo "deploy artifacts missing (DEPLOY='$DEPLOY')" >&2
    exit 3
fi
echo "DEPLOY=$DEPLOY"

MACHINE=eshine-qemu-a57-type1 bitbake eshine-image > /dev/null
IMAGE_DEPLOY="$(MACHINE=eshine-qemu-a57-type1 bitbake -e eshine-image \
    | sed -n 's/^DEPLOYDIR="\(.*\)"/\1/p')"
IMG="$IMAGE_DEPLOY/eshine-image"
if [ ! -f "$IMG/run.sh" ] || [ ! -f "$IMG/manifest.json" ] || \
   [ ! -f "$IMG/boot/eshine.elf" ]; then
    echo "image assembly missing (IMG='$IMG')" >&2
    exit 4
fi
echo "IMAGE=$IMG"
