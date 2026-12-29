# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu

SUMMARY = "Developer tooling packagegroup for optional eshine-image-dev"
DESCRIPTION = "Optional developer debugging, networking, and benchmarking \
packages for VM2 Linux rootfs development images. Not included in \
eshine-image (minimal/release) or tools/ramfs-release.allowlist because \
gdb is licensed under GPL-3.0-only."
require recipes-eshine/eshine-dev.inc
inherit packagegroup
RDEPENDS:${PN} = "${ESHINE_DEV_PACKAGES}"
