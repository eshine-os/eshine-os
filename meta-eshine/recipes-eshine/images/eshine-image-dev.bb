# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu

SUMMARY = "eshine-os optional developer image (non-release, opt-in)"
DESCRIPTION = "Optional developer Yocto image extending the base Linux \
rootfs with debugging, profiling, and networking tools (dropbear, openssl, \
strace, gdb, iproute2, fio, iperf3) alongside eshine-rtos deployment \
artifacts. Leaves eshine-image (minimal/release) and \
tools/ramfs-release.allowlist untouched and free of GPLv3."
# Image assembly recipe metadata is BSD-2-Clause; integrated target packages
# retain their upstream SPDX licenses documented in eshine-image-dev-sbom.yaml.
LICENSE = "BSD-2-Clause"
LIC_FILES_CHKSUM = "file://${COMMON_LICENSE_DIR}/BSD-2-Clause;md5=cb641bc04cda31daea61b1bc15da69f"

PV = "27.04"

inherit core-image

# Ensure EL2 hypervisor and VM0 RTOS artifacts are deployed alongside the
# optional developer rootfs without altering eshine-image.bb.
EXTRA_IMAGEDEPENDS += "eshine-rtos"

# Opt-in developer image features and packages. Note: gdb is GPL-3.0-only
# and is deliberately isolated to this optional image; production builds
# keep INCOMPATIBLE_LICENSE = "GPL-3.0* LGPL-3.0* AGPL-3.0*".
IMAGE_FEATURES += "debug-tweaks"

ESHINE_DEV_PACKAGES = " \
    dropbear \
    openssl \
    strace \
    gdb \
    iproute2 \
    fio \
    iperf3 \
"

IMAGE_INSTALL += " \
    packagegroup-eshine-dev \
"

# Record static SBOM and per-package license inventory in the image rootfs
# alongside BitBake's standard license manifest / create-spdx output.
ROOTFS_POSTPROCESS_COMMAND += "eshine_write_dev_sbom;"

eshine_write_dev_sbom () {
    install -d "${IMAGE_ROOTFS}/etc/eshine"
    cat > "${IMAGE_ROOTFS}/etc/eshine/dev-sbom.json" <<'SBOMEOF'
{
  "image": "eshine-image-dev",
  "profile": "dev-opt-in",
  "minimal_image_untouched": true,
  "ramfs_release_allowlist_gplv3_free": true,
  "packages": [
    {"name": "dropbear", "license": "MIT", "gplv3": false},
    {"name": "openssl",  "license": "Apache-2.0", "gplv3": false},
    {"name": "strace",   "license": "LGPL-2.1-or-later AND GPL-2.0-or-later", "gplv3": false},
    {"name": "gdb",      "license": "GPL-3.0-only AND LGPL-3.0-only", "gplv3": true},
    {"name": "iproute2", "license": "GPL-2.0-only", "gplv3": false},
    {"name": "fio",      "license": "GPL-2.0-only", "gplv3": false},
    {"name": "iperf3",   "license": "BSD-3-Clause", "gplv3": false}
  ]
  }
SBOMEOF
}
