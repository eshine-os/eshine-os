# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu

SUMMARY = "eshine-os optional developer image (non-release, opt-in)"
DESCRIPTION = "Developer Linux rootfs with tools and a separate RTOS deployment."
require recipes-eshine/eshine-dev.inc
IMAGE_FSTYPES = "tar.bz2"
inherit core-image
EXTRA_IMAGEDEPENDS += "eshine-rtos:do_deploy"
IMAGE_FEATURES += "debug-tweaks"
IMAGE_INSTALL += "packagegroup-eshine-dev"

# license_image writes the installed package inventory after rootfs cleanup.
ROOTFS_POSTUNINSTALL_COMMAND:append = " eshine_write_dev_sbom;"
python eshine_write_dev_sbom() {
    import json
    from pathlib import Path
    manifest = Path(d.expand("${LICENSE_DIRECTORY}/${SSTATE_PKGARCH}/${IMAGE_NAME}/license.manifest"))
    packages = []
    for record in manifest.read_text().strip().split("\n\n"):
        fields = dict(line.split(": ", 1) for line in record.splitlines())
        packages.append(dict(name=fields["PACKAGE NAME"], version=fields["PACKAGE VERSION"],
                             recipe=fields["RECIPE NAME"], license=fields["LICENSE"]))
    missing = set(d.getVar("ESHINE_DEV_PACKAGES").split()) - {p["name"] for p in packages}
    if missing:
        bb.fatal("Missing developer packages: %s" % sorted(missing))
    out = Path(d.getVar("IMAGE_ROOTFS")) / "etc/eshine/dev-sbom.json"
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(dict(image=d.getVar("PN"), profile="dev-opt-in",
                                   packages=packages), indent=2) + "\n")
}
