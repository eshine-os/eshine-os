# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Offline regression tests for bundled sources."""
import io
from pathlib import Path
import sys
import tarfile
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from deps import bundled  # noqa: E402


class BundledTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        (self.root / "3rd").mkdir()
        self.c = next(c for c in bundled.load_manifest(bundled.ROOT / "3rd/manifest.yaml")
                      if c["name"] == "cjson")
        self.archive = self.root / self.c["artifact"]
        self.archive.write_bytes(bundled.verified(self.c))
        self.enterContext(patch.object(bundled, "ROOT", self.root))

    def replace(self, extra=None):
        with tarfile.open(self.archive) as src:
            entries = [(m, src.extractfile(m).read() if m.isfile() else b"") for m in src]
        with tarfile.open(self.archive, "w:gz") as dst:
            for member, data in entries:
                if member.name.endswith("/cJSON.h"):
                    data += b"// updated\n"
                    member.size = len(data)
                dst.addfile(member, io.BytesIO(data))
            if extra:
                dst.addfile(tarfile.TarInfo(extra))
        self.c["sha256"] = bundled.sha256_file(self.archive)

    def test_same_version_replacement(self):
        def extract(name):
            dest = self.root / name
            dest.mkdir()
            return (bundled.inspect_archive(self.c, dest) / "cJSON.h").read_bytes()

        before = extract("first")
        self.replace()
        self.assertEqual(extract("second"), before + b"// updated\n")

    def test_bad_digest_before_extraction(self):
        self.archive.write_bytes(b"bad")
        with self.assertRaisesRegex(ValueError, "sha256 mismatch"):
            bundled.inspect_archive(self.c, self.root)
        self.assertEqual(list(self.root.iterdir()), [self.root / "3rd"])

    def test_extra_file_and_traversal(self):
        self.replace("cJSON-1.7.18/extra")
        with self.assertRaisesRegex(ValueError, "unexpected core"):
            bundled.inspect_archive(self.c)
        self.replace("cJSON-1.7.18/../outside")
        with self.assertRaisesRegex(ValueError, "invalid member"):
            bundled.inspect_archive(self.c)

    def test_duplicate_keys(self):
        manifest = self.root / "manifest.yaml"
        for field in ("name", "artifact", "external"):
            manifest.write_text(f"components:\n  - name: one\n    {field}: x\n"
                                f"  - name: two\n    {field}: x\n")
            with self.assertRaisesRegex(ValueError, "duplicate"):
                bundled.load_manifest(manifest)


class InventoryTests(unittest.TestCase):
    def test_drift(self):
        import shutil
        import subprocess

        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for directory in ("3rd", "LICENSES"):
                shutil.copytree(bundled.ROOT / directory, root / directory)
            for name in ("NOTICE", "REUSE.toml", "LICENSING.md", "LICENSE",
                         "tools/artifacts.json", "tools/sbom-check.py", "tools/image/allowlist.py",
                         "tools/ramfs-release.allowlist", "tools/deps/bundled.py"):
                (root / name).parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(bundled.ROOT / name, root / name)
            cmd = [sys.executable, str(root / "tools/sbom-check.py")]
            subprocess.run(cmd, check=True, capture_output=True)
            for name, old, error in (
                    ("3rd/LEDGER.md", "| musl |", "regenerate LEDGER"),
                    ("NOTICE", "  glibc ", "inconsistent entry"),
                    ("tools/artifacts.json", '"version": "', "external pin mismatch"),
                    ("3rd/notices/cjson-LICENSE.txt", "Copyright", "notice mismatch")):
                with self.subTest(name=name):
                    path = root / name
                    text = path.read_text()
                    path.write_text(text.replace(old, old + "bad", 1))
                    result = subprocess.run(cmd, capture_output=True, text=True)
                    path.write_text(text)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn(error, result.stdout + result.stderr)
