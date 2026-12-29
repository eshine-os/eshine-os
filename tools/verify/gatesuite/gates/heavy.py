# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Heavy gates: local/release only (Yocto image + release/container audit)."""

from __future__ import annotations

import sys
import os
import re
import subprocess
from pathlib import Path

from ..registry import gate
from ..session import QemuSession

_BUILD_CACHE: dict[str, str] = {}


def _build(ctx) -> dict[str, str]:
    """Run the Yocto build script once; return {DEPLOY, IMAGE}."""
    if _BUILD_CACHE:
        return _BUILD_CACHE
    env = ctx.env
    rb = subprocess.run(["bash", "scripts/build/yocto-build.sh"],
                        capture_output=True, text=True, cwd=env.repo,
                        timeout=1800)
    if rb.returncode != 0:
        raise AssertionError("yocto build failed: %r / %r"
                             % (rb.stdout[-400:], rb.stderr[-400:]))
    out: dict[str, str] = {}
    for key in ("DEPLOY", "IMAGE"):
        m = re.search(r"^%s=(\S+)$" % key, rb.stdout, re.M)
        if m:
            out[key] = m.group(1)
    if "DEPLOY" not in out:
        raise AssertionError("yocto build output missing DEPLOY=: %r"
                             % rb.stdout[-400:])
    _BUILD_CACHE.update(out)
    return out


def _boot_product(ctx, argv: list[str], sock: str) -> None:
    """Boot a product QEMU/run.sh, drive it to a musl hello, then stop."""
    log = os.path.join(ctx.env.log_dir, "product-%d.log" % os.getpid())
    session = QemuSession(argv, sock, log, name="product-boot")
    try:
        session.start(b"hypervisor> ", connect_timeout_s=90.0,
                      banner_timeout_s=30.0, retries=1)
        p = session.mark()
        session.send("vmcreate 0\n")
        session.expect("vm0: CREATED", 15.0, start=p)
        p = session.mark()
        session.send("vmrun 0\n")
        session.expect("rtos: up", 30.0, start=p)
        session.expect("init: minimal recovery image", 20.0, start=p)
        p = session.mark()
        session.send("vmconsole 0\n")
        session.expect("console -> vm", 10.0, start=p)
        p = session.mark()
        session.send("\n")
        session.expect("rescue> ", 20.0, start=p)
        p = session.mark()
        session.send("hello\n")
        session.expect("musl: hello from /bin/hello", 60.0, start=p)
        session.expect("run: exited code=0", 15.0, start=p)
    finally:
        session.close()


def _check_image_licenses(repo, imgdir):
    for rel in ("LICENSE", "LICENSES/GPL-2.0-only.txt", "LICENSES/BSD-2-Clause.txt",
                "LICENSES/MIT.txt", "LICENSES/Zlib.txt",
                "3rd/notices/musl-COPYRIGHT.txt", "3rd/notices/arm-musl-aarch64-MIT.txt",
                "3rd/notices/cjson-LICENSE.txt", "3rd/notices/zlib-LICENSE.txt"):
        installed = Path(imgdir) / rel
        if not installed.is_file():
            raise AssertionError("image missing %s" % rel)
        if installed.read_bytes() != (Path(repo) / rel).read_bytes():
            raise AssertionError("image differs from repository: %s" % rel)


@gate("55.heavy.yocto_image", "yocto image aggregate (sha256 manifest) + recovery shell boots musl hello",
      fixture=None, suites=("heavy",), status="heavy",
      artifacts=("yocto",), timeout_s=1800.0,
      timeout_note="build subprocess 1800s + independent boot session (connect 90s, banner 30s, step expects <=60s); no unified runner cap")
def gate_heavy_yocto_image(ctx):
    env = ctx.env
    imgdir = _build(ctx).get("IMAGE", "")
    if not imgdir:
        raise AssertionError("yocto build output missing IMAGE=")
    for f in ("boot/eshine.elf", "boot/rtos.bin", "boot/guest2.bin",
              "boot/eshine-ramfs.cpio", "run.sh", "manifest.json",
              "LICENSING.md", "NOTICE", "ramfs-release.allowlist"):
        if not os.path.isfile(os.path.join(imgdir, f)):
            raise AssertionError("image missing %s" % f)
    _check_image_licenses(env.repo, imgdir)
    subprocess.run([sys.executable, "tools/image/assemble_release.py", "--verify",
                    imgdir, env.repo], cwd=env.repo, check=True)
    sock = os.path.join(env.run_dir, "image-%d.sock" % os.getpid())
    _boot_product(ctx, ["bash", os.path.join(imgdir, "run.sh"), sock], sock)


@gate("56.heavy.release_scripts", "Dockerfile.build pinned toolchain + docker-build/make-release audit hooks",
      fixture=None, suites=("heavy",), status="heavy",
      artifacts=("docker",), timeout_s=120.0,
      timeout_note="syntax and toolchain checks 30s per subprocess; no unified runner cap")
def gate_heavy_release_scripts(ctx):
    env = ctx.env
    docker_files = ("docker/Dockerfile.build",
                    "scripts/build/docker-build.sh",
                    "scripts/release/make-release.sh",
                    "docker/check-toolchain.sh",
                    "scripts/container.sh")
    for p in docker_files:
        if not os.path.isfile(os.path.join(env.repo, p)):
            raise AssertionError("missing: %s" % p)
    with open(os.path.join(env.repo, "docker/Dockerfile.build"),
              encoding="utf-8") as f:
        dtext = f.read()
    for needle in ("FROM ubuntu:24.04", "gcc-aarch64-linux-gnu",
                   "binutils-aarch64-linux-gnu", "qemu-system-arm",
                   "device-tree-compiler"):
        if needle not in dtext:
            raise AssertionError("Dockerfile.build lacks %r" % needle)
    for p in (*docker_files[1:], "scripts/build/setup-yocto.sh", "scripts/build/yocto-common.sh",
              "scripts/build/yocto-build.sh", "scripts/release/archive-source.sh"):
        r = subprocess.run(["bash", "-n", os.path.join(env.repo, p)],
                           capture_output=True, timeout=30)
        if r.returncode != 0:
            raise AssertionError("bash -n failed on %s: %s"
                                 % (p, r.stderr.decode()[-200:]))
    with open(os.path.join(env.repo, "scripts/build/docker-build.sh"),
              encoding="utf-8") as f:
        dbsh = f.read()
    for needle in ("scripts/container.sh", "sbom-check.py"):
        if needle not in dbsh:
            raise AssertionError("docker-build.sh lacks %r" % needle)
    with open(os.path.join(env.repo, "docker/check-toolchain.sh"),
              encoding="utf-8") as f:
        check = f.read()
    for needle in ("GCC_PIN", "pin_of", "check binutils", "check qemu", "-machine help"):
        if needle not in check:
            raise AssertionError("check-toolchain.sh lacks %r" % needle)
    # Inside the toolchain image, exercise the checkout without nested Docker.
    command = (["sh", "docker/check-toolchain.sh", "3rd/manifest.yaml"]
               if os.path.isfile("/opt/toolchain/packages.tsv")
               else ["scripts/container.sh", "check"])
    subprocess.run(command, cwd=env.repo, check=True, timeout=30)
