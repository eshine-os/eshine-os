# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
require recipes-eshine/eshine-bsd.inc
ESHINE_DEV_PACKAGES = "dropbear openssl strace gdb iproute2 fio iperf3"
python () {
    if d.getVar("ESHINE_DEV") != "1":
        raise bb.parse.SkipRecipe("use scripts/build/setup-yocto.sh dev")
    if "openembedded-layer" not in d.getVar("BBFILE_COLLECTIONS").split():
        bb.fatal("eshine dev requires meta-oe")
}
