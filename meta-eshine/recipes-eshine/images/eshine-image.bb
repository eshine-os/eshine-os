# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu


SUMMARY = "eshine-os image: aggregated bootable deployment set"
DESCRIPTION = "Aggregates eshine-rtos deployed artifacts (eshine.elf \
hypervisor, rtos.bin VM0, guest2.bin bare-metal guest, ramfs.cpio) into \
an image directory with a generated run.sh boot entry and manifest.json \
artifact ledger. Boot params come from the machine definition."
# Image metadata/assembly recipe is BSD-2-Clause; deployed payloads carry
# their own SPDX licenses (see payload_licenses in manifest.json and
# LICENSING.md).
require recipes-eshine/eshine-bsd.inc
python () {
    if d.getVar("ESHINE_DEV") == "1":
        raise bb.parse.SkipRecipe("release requires a separate build directory")
}
inherit deploy nopackages
INHIBIT_DEFAULT_DEPS = "1"
PACKAGES = ""
FILESEXTRAPATHS:prepend := "${ESHINE_REPO}/tools/image:"
SRC_URI = "file://assemble_release.py file://allowlist.py"
S = "${WORKDIR}"
do_compile[noexec] = "1"
do_deploy[depends] += "eshine-rtos:do_deploy"
do_deploy () {
    python3 "${WORKDIR}/assemble_release.py" "${DEPLOY_DIR_IMAGE}" "${DEPLOYDIR}/eshine-image" \
        "${DEPLOY_DIR_IMAGE}/source/eshine-os-${PV}-src.tar.gz" "${PV}" "archive" \
        "${MACHINE}" "${ESHINE_QEMU_MACHINE}" "${ESHINE_QEMU_CPU}" "${ESHINE_QEMU_MEMORY}" \
        "${ESHINE_QEMU_CPUS}" "${ESHINE_QEMU_RTOS_ADDR}" "${ESHINE_QEMU_GUEST2_ADDR}"
}
addtask deploy after do_compile before do_build
