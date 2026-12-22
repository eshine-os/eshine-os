# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu

SUMMARY = "Developer tooling packagegroup for optional eshine-image-dev"
DESCRIPTION = "Optional developer debugging, networking, and benchmarking \
packages for VM2 Linux rootfs development images. Not included in \
eshine-image (minimal/release) or tools/ramfs-release.allowlist because \
gdb is licensed under GPL-3.0-only."
LICENSE = "BSD-2-Clause"
LIC_FILES_CHKSUM = "file://${COMMON_LICENSE_DIR}/BSD-2-Clause;md5=cb641bc04cda31daea61b1bc15da69f"

require recipes-eshine/eshine-version.inc

inherit packagegroup

# Explicit per-package license inventory is maintained in
# meta-eshine/recipes-eshine/images/eshine-image-dev-sbom.yaml.
# Opt-in dev-only set; gdb requires relaxing INCOMPATIBLE_LICENSE only
# for explicit developer image builds.
RDEPENDS:${PN} = " \
    dropbear \
    openssl \
    strace \
    gdb \
    iproute2 \
    fio \
    iperf3 \
"
