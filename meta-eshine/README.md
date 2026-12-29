<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 Julian Chu -->
# Yocto recovery deployment and optional developer rootfs

Run from the repository root on a Linux host with the Scarthgap build
prerequisites, Git, Python 3, cpio, QEMU and the GNU AArch64 cross tools.
The layer targets eshine-qemu-a57-type1 (4 cores, 512 MiB). It does not
package the default 8c4g dual Linux system.

## Recovery release

```bash
scripts/build/setup-yocto.sh
scripts/build/yocto-build.sh
```

Setup pins Poky to the commit in scripts/build/yocto-common.sh and preserves
existing configuration files. Use a fresh ESHINE_YOCTO_BUILD if migrating
a custom configuration. The wrapper builds eshine-image and prints DEPLOY
and IMAGE from BitBake's DEPLOY_DIR_IMAGE. Use the rtos argument for just
eshine-rtos. The deploy directory includes eshine-toolchain.txt.
The image contains run.sh (waits for a serial socket client), four boot
artifacts, notices, licenses, the source archive and manifest.json.
The release configuration excludes GPL-3.0*, LGPL-3.0* and AGPL-3.0* recipes.
The recovery RAMFS is limited to tools/ramfs-release.allowlist.

The wrapper archives committed HEAD under ESHINE_WORK/yocto-source
(default .work/yocto-source). Direct BitBake use requires a current archive.
Run scripts/release/archive-source.sh after changing HEAD. Stale archives
or mismatched commit and SHA-256 records stop parsing. Old archives under
the layer's files directory are unused. For an isolated rebuild, select a
new ESHINE_YOCTO_BUILD and run setup again. To clean just one recipe, run
`bitbake -c clean eshine-image` in the initialized release environment.

## Developer rootfs

```bash
scripts/build/setup-yocto.sh dev
scripts/build/yocto-build.sh dev
```

The dev build uses a separate directory ending in -dev, adds the pinned
meta-oe layer, and permits gdb. It needs network access to fetch upstream
sources on a cold build. Keep debug-tweaks and SSH confined to isolated
development environments. The tar.bz2 rootfs uses an external kernel.
It is deployed alongside RTOS artifacts. It does not boot a Linux VM.
The packagegroup consumes eshine-dev.inc. The build checks those packages
against the installed license manifest and writes names, versions, recipes
and licenses to /etc/eshine/dev-sbom.json.

## Checks

CI discovers test_yocto.py in the verification unit tests. After release
setup, run `python3 tools/verify/gate_suite.py --gates 55 --strict-artifacts`
to build and check the deployed manifest, source, licenses and embedded
RAMFS, then boot the recovery shell and run hello. Gate 56 checks release
script syntax and container requirements. The optional dev build checks
the packaged inventory separately.
