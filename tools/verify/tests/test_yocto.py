# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Offline checks for both release producers and the optional Yocto layer."""
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import textwrap
import unittest
from unittest.mock import Mock

ROOT = Path(__file__).resolve().parents[3]
RECIPES = ROOT / "meta-eshine/recipes-eshine"
sys.path.insert(0, str(ROOT / "tools/image"))
from assemble_release import assemble, verify
from cpio_newc import pack_entry, trailer


class YoctoTest(unittest.TestCase):
    def test_metadata(self):
        version = (ROOT / "VERSION").read_text().strip().split("-")[0]
        self.assertIn(f'PV = "{version}"', (RECIPES / "eshine-version.inc").read_text())
        for path in [*RECIPES.rglob("*.bb"), *RECIPES.glob("*.inc")]:
            for name, digest in re.findall(r'file://([^;\s]+);md5=(\w+)', path.read_text()):
                self.assertRegex(digest, r"^[a-f0-9]{32}$")
                if name == "${COMMON_LICENSE_DIR}/BSD-2-Clause":
                    self.assertEqual(digest, "cb641bc04cda31daea161b1bc15da69f")
                else:
                    self.assertEqual(digest, hashlib.md5((ROOT / name).read_bytes()).hexdigest())
        policy = (RECIPES / "eshine-dev.inc").read_text()
        packages = re.search(r'ESHINE_DEV_PACKAGES = "(.*?)"', policy)[1].split()
        self.assertCountEqual(packages, "dropbear openssl strace gdb iproute2 fio iperf3".split())
        self.assertIn('d.getVar("ESHINE_DEV") != "1"', policy)
        group = (RECIPES / "packagegroups/packagegroup-eshine-dev.bb").read_text()
        self.assertIn('RDEPENDS:${PN} = "${ESHINE_DEV_PACKAGES}"', group)
        self.assertNotIn("packagegroup-eshine-dev", (RECIPES / "images/eshine-image.bb").read_text())
        allow = (ROOT / "tools/ramfs-release.allowlist").read_text().splitlines()
        self.assertFalse({Path(x).name for x in allow}.intersection(packages))

    def test_installed_inventory(self):
        recipe = (RECIPES / "images/eshine-image-dev.bb").read_text()
        body = recipe.split("python eshine_write_dev_sbom() {", 1)[1].split("\n}", 1)[0]
        hook = compile(textwrap.dedent(body), "eshine_write_dev_sbom", "exec")
        with tempfile.TemporaryDirectory() as tmp:
            manifest = Path(tmp) / "license.manifest"
            manifest.write_text("PACKAGE NAME: gdb\nPACKAGE VERSION: 14\n"
                                "RECIPE NAME: gdb\nLICENSE: GPL-3.0-only\n\n"
                                "PACKAGE NAME: libextra\nPACKAGE VERSION: 2\n"
                                "RECIPE NAME: extra\nLICENSE: MIT\n\n")
            values = dict(IMAGE_ROOTFS=tmp, PN="eshine-image-dev", ESHINE_DEV_PACKAGES="gdb")
            d, bb = Mock(), Mock()
            d.expand.return_value = str(manifest)
            d.getVar.side_effect = values.get
            bb.fatal.side_effect = ValueError("missing package")
            exec(hook, dict(d=d, bb=bb))
            inventory = json.loads((Path(tmp) / "etc/eshine/dev-sbom.json").read_text())
            self.assertEqual([p["name"] for p in inventory["packages"]], ["gdb", "libextra"])
            self.assertEqual(inventory["packages"][1]["version"], "2")
            values["ESHINE_DEV_PACKAGES"] += " fio"
            with self.assertRaisesRegex(ValueError, "missing package"):
                exec(hook, dict(d=d, bb=bb))

    def test_archive_and_release(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            env = dict(os.environ, ESHINE_SOURCE_DIR=tmp)
            script = ROOT / "scripts/release/archive-source.sh"
            subprocess.run([script], env=env, check=True)
            archive, = root.glob("*.tar.gz")
            version = archive.name[len("eshine-os-"):-len(".tar.gz")]
            commit = Path(str(archive) + ".commit").read_text().strip()
            build = root / "build/qemu_virt/4c"
            (build / "resources").mkdir(parents=True)
            (build / "resources/qemu.args").write_text("-cpu cortex-a57 -m 512 -smp 4\n0x50000000 0x51000000 0 0\n")
            for name in ("tools", "LICENSE", "LICENSING.md", "NOTICE", "LICENSES", "3rd"):
                (root / name).symlink_to(ROOT / name)
            names = (ROOT / "tools/ramfs-release.allowlist").read_text().splitlines()
            entries = b"".join(pack_entry(name, b"x") for name in names)
            for name in ("eshine.elf", "guest2.bin"):
                (root / name).write_bytes(b"test")
            for extra in (False, True):
                data = entries + (pack_entry("bin/extra", b"x") if extra else b"") + trailer()
                (build / "ramfs.cpio").write_bytes(data)
                (root / "rtos.bin").write_bytes(b"rtos" + data)
                img = root / "image"
                if extra:
                    with self.assertRaisesRegex(ValueError, "RAMFS mismatch"):
                        assemble(root, img, archive, version, commit)
                    break
                assemble(root, img, archive, version, commit)
                verify(img, ROOT)
                path = img / "manifest.json"
                original = path.read_text()
                for field, value in (("artifacts", []), ("commit", "old"),
                                     ("corresponding_source", {"sha256": "bad"})):
                    doc = json.loads(original)
                    doc[field] = value
                    path.write_text(json.dumps(doc))
                    with self.assertRaisesRegex(ValueError, "manifest"):
                        verify(img, ROOT)
                path.write_text(original)
                extra_file = img / "source" / archive.name
                extra_file.write_bytes(b"extra")
                with self.assertRaisesRegex(ValueError, "source artifact"):
                    verify(img, ROOT)
                extra_file.unlink()
                (img / json.loads(original)["corresponding_source"]["path"]).write_bytes(b"wrong")
                with self.assertRaisesRegex(ValueError, "manifest"):
                    verify(img, ROOT)
            archive.write_bytes(b"wrong")
            result = subprocess.run([script, "--check"], env=env, capture_output=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(b"Stale Yocto archive", result.stderr)
