# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu


SUMMARY = "eshine-rtos: from-scratch ARM64 type-1 hypervisor + RTOS"
DESCRIPTION = "From-scratch clean-room ARM64 Type-1 hypervisor with a \
microkernel-style RTOS guest (EL0 userland: shell, per-process address \
spaces, three-phase IPC, resource servers, musl userland). Deploy-only \
recipe: eshine.elf (EL2 hypervisor) + rtos.bin (VM0) + guest2.bin (bare-metal guest)."
LICENSE = "GPL-2.0-only & BSD-2-Clause & MIT & Zlib"
LIC_FILES_CHKSUM = " \
    file://LICENSES/GPL-2.0-only.txt;md5=3d26203303a722dedc6bf909d95ba815 \
    file://LICENSES/BSD-2-Clause.txt;md5=9e16594a228301089d759b4f178db91f \
    file://LICENSES/MIT.txt;md5=3912d958d00bac4a6b550f75d7c806bb \
    file://LICENSES/Zlib.txt;md5=f280d30a16e2d9de7ef0e99da64c78fd \
"

SECTION = "base"
require recipes-eshine/eshine-version.inc

# Use the cross tools listed in HOSTTOOLS instead of building gcc-cross.
ESHINE_ARCHIVE = "eshine-os-${PV}.tar.gz"
FILESEXTRAPATHS:prepend := "${ESHINE_SOURCE_DIR}:"
BB_DONT_CACHE = "1"
python () {
    import subprocess
    import os
    repo = d.getVar("ESHINE_REPO")
    env = dict(os.environ, ESHINE_SOURCE_DIR=d.getVar("ESHINE_SOURCE_DIR"))
    if d.getVar("ESHINE_DEV") != "1":
        required = {"GPL-3.0*", "LGPL-3.0*", "AGPL-3.0*"}
        if required.difference((d.getVar("INCOMPATIBLE_LICENSE") or "").split()):
            bb.fatal("Incomplete release INCOMPATIBLE_LICENSE")
    subprocess.check_call(["bash", repo + "/scripts/release/archive-source.sh", "--check"], env=env)
}
SRC_URI = "file://${ESHINE_ARCHIVE}"

# The local fetcher extracts the tarball without keeping it in WORKDIR.
# Preserve the original bytes for the corresponding source in do_deploy.
python do_unpack:append() {
    import os
    name = d.getVar("ESHINE_ARCHIVE")
    archive = bb.fetch2.localpath("file://" + name, d)
    bb.utils.copyfile(archive, os.path.join(d.getVar("WORKDIR"), name))
}

S = "${WORKDIR}/eshine-os-${PV}"

INHIBIT_DEFAULT_DEPS = "1"
DEPENDS = ""

EXTRA_OEMAKE = "ESHINE_PROFILE=4c CROSS=aarch64-linux-gnu- RAMFS_ALLOWLIST=tools/ramfs-release.allowlist"

do_compile () {
    make ${EXTRA_OEMAKE}
}

inherit deploy nopackages

do_deploy () {
    for tool in gcc ld objcopy ar; do
        aarch64-linux-gnu-$tool --version | head -1
    done > "${DEPLOYDIR}/eshine-toolchain.txt"
    install -m 0644 build/qemu_virt/4c/resources/qemu.args ${DEPLOYDIR}/eshine-qemu.args
    install -m 0644 eshine.elf ${DEPLOYDIR}/eshine.elf
    install -m 0644 rtos.bin    ${DEPLOYDIR}/rtos.bin
    install -m 0644 guest2.bin  ${DEPLOYDIR}/guest2.bin
    install -m 0644 build/qemu_virt/4c/ramfs.cpio ${DEPLOYDIR}/eshine-ramfs.cpio
    install -d ${DEPLOYDIR}/compliance/LICENSES ${DEPLOYDIR}/compliance/3rd/notices ${DEPLOYDIR}/source
    install -m 0644 LICENSE LICENSING.md NOTICE ${DEPLOYDIR}/compliance/
    install -m 0644 tools/ramfs-release.allowlist ${DEPLOYDIR}/compliance/ramfs-release.allowlist
    install -m 0644 LICENSES/*.txt ${DEPLOYDIR}/compliance/LICENSES/
    install -m 0644 3rd/notices/*.txt ${DEPLOYDIR}/compliance/3rd/notices/
    install -m 0644 ${WORKDIR}/${ESHINE_ARCHIVE} ${DEPLOYDIR}/source/eshine-os-${PV}-src.tar.gz
}
addtask deploy after do_compile before do_build
