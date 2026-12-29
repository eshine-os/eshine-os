# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Environment paths and artifact preflight (mirrors scripts/env.sh)."""

from __future__ import annotations

from collections import ChainMap
from collections.abc import Mapping
import dataclasses
import os
import shutil
import subprocess
import sys

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(
    os.path.abspath(__file__)))))


@dataclasses.dataclass(frozen=True)
class Env:
    repo: str
    work: str
    run_dir: str
    log_dir: str
    qemu: str
    gdb: str
    elf: str
    rtos_bin: str
    guest2: str
    linux_img: str
    initramfs: str
    busybox: str
    version: str
    banner: bytes
    profile: str = "4c"

    full_linux_dir: str = ""
    ramfs: str = ""

    def ensure_dirs(self) -> None:
        os.makedirs(self.run_dir, exist_ok=True)
        os.makedirs(self.log_dir, exist_ok=True)


def _build_env(environ: Mapping[str, str]) -> Env:
    work = environ.get("ESHINE_WORK", os.path.join(REPO, ".work"))
    run_dir = environ.get("ESHINE_RUN_DIR", os.path.join(work, "run"))
    log_dir = environ.get("ESHINE_LOG_DIR", os.path.join(work, "logs"))
    local_qemu = os.path.join(work, "qemu-10.2.1", "bin", "qemu-system-aarch64")
    qemu = environ.get("ESHINE_QEMU") or "qemu-system-aarch64"
    if (not environ.get("ESHINE_QEMU") and not shutil.which(qemu)
            and os.path.isfile(local_qemu) and os.access(local_qemu, os.X_OK)):
        qemu = local_qemu
    linux_dir = environ.get("ESHINE_LINUX_DIR", os.path.join(work, "linux"))
    with open(os.path.join(REPO, "VERSION"), encoding="utf-8") as vf:
        version = vf.read().strip()
    profile = environ.get("ESHINE_PROFILE", "4c")
    if profile not in ("4c", "8c", "8c4g", "12c8g"):
        raise ValueError(f"unsupported QEMU profile {profile}")
    images = REPO if profile == "4c" else os.path.join(REPO, "build", "qemu_virt", profile)
    return Env(
        profile=profile,
        full_linux_dir=linux_dir,
        repo=REPO,
        work=work,
        run_dir=run_dir,
        log_dir=log_dir,
        qemu=qemu,
        gdb=environ.get("ESHINE_GDB", "gdb-multiarch"),
        elf=os.path.join(images, "eshine.elf"),
        rtos_bin=os.path.join(images, "rtos.bin"),
        guest2=os.path.join(images, "guest2.bin"),
        linux_img=environ.get(
            "ESHINE_LINUX_IMAGE",
            os.path.join(linux_dir, "linux-6.6", "arch/arm64/boot/Image")),
        initramfs=environ.get(
            "ESHINE_INITRAMFS", os.path.join(linux_dir, "initramfs.cpio")),
        busybox=environ.get(
            "ESHINE_BUSYBOX",
            os.path.join(REPO, "tools/ramfs/bin/busybox")),
        ramfs=environ.get(
            "ESHINE_RAMFS",
            os.path.join(REPO, "build", "qemu_virt", profile, "ramfs.cpio")),
        version=version,
        banner=("eshine-os " + version).encode(),
    )


# Backward-compatible module-level defaults resolved once at import time.
_DEFAULT_ENV = _build_env(os.environ)
WORK = _DEFAULT_ENV.work
RUN_DIR = _DEFAULT_ENV.run_dir
LOG_DIR = _DEFAULT_ENV.log_dir
QEMU = _DEFAULT_ENV.qemu
GDB = _DEFAULT_ENV.gdb
ELF = _DEFAULT_ENV.elf
RTOS_BIN = _DEFAULT_ENV.rtos_bin
GUEST2 = _DEFAULT_ENV.guest2
LINUX_DIR = os.environ.get("ESHINE_LINUX_DIR", os.path.join(WORK, "linux"))
LINUX_IMG = _DEFAULT_ENV.linux_img
INITRAMFS = _DEFAULT_ENV.initramfs
BB = _DEFAULT_ENV.busybox
RAMFS = _DEFAULT_ENV.ramfs
VERSION = _DEFAULT_ENV.version
BANNER = _DEFAULT_ENV.banner


def load_env(overrides: Mapping[str, str] | None = None) -> Env:
    environ = ChainMap(overrides, os.environ) if overrides else os.environ
    env = _build_env(environ)
    env.ensure_dirs()
    return env


def _read_cpio_newc_member(path: str, member: str) -> bytes | None:
    """Return raw bytes for `member` in a SVR4 newc CPIO archive, or None."""
    with open(path, "rb") as fh:
        raw = fh.read()
    off = 0
    total = len(raw)
    while off < total:
        if off + 110 > total or raw[off:off + 6] != b"070701":
            raise ValueError("invalid newc header at offset %d" % off)
        hdr = raw[off:off + 110]
        try:
            filesize = int(hdr[54:62], 16)
            namesize = int(hdr[94:102], 16)
        except ValueError as exc:
            raise ValueError("bad newc hex field at offset %d" % off) from exc
        if namesize < 1:
            raise ValueError("empty newc name at offset %d" % off)
        name_start = off + 110
        name_end = name_start + namesize
        data_start = (name_end + 3) & ~3
        data_end = data_start + filesize
        next_off = (data_end + 3) & ~3
        if data_end > total or next_off > total:
            raise ValueError("truncated newc entry at offset %d" % off)
        name = raw[name_start:name_end].rstrip(b"\x00").decode("utf-8", errors="replace")
        if name == "TRAILER!!!":
            return None
        if name.startswith("./"):
            name = name[2:]
        if name == member:
            return raw[data_start:data_end]
        off = next_off
    raise ValueError("missing newc TRAILER!!! in %s" % path)


def artifact_problems(tag: str, env: Env) -> list[str]:
    """Return human-readable reasons why artifact group `tag` is unusable."""
    out: list[str] = []
    if tag == "none":
        return out
    if tag == "8c4g":
        build = os.path.join(env.repo, "build/qemu_virt/8c4g")
        rtos_8c4g = os.path.join(build, "rtos.bin")
        for path in (os.path.join(build, "eshine.elf"), rtos_8c4g,
                     os.path.join(build, "resources/qemu.args"), env.linux_img,
                     os.path.join(env.full_linux_dir, "linux-6.6-rt15/arch/arm64/boot/Image"),
                     os.path.join(env.full_linux_dir, "full.cpio")):
            if not os.path.isfile(path):
                out.append(f"missing {path} (run make prepare-8c4g)")
        ramfs = os.path.join(build, "ramfs.cpio")
        if not os.path.isfile(ramfs) or not os.path.getsize(ramfs):
            out.append(f"missing packed ramfs {ramfs} (run make prepare-8c4g)")
        elif os.path.isfile(rtos_8c4g):
            with open(ramfs, "rb") as rf:
                ramfs_bytes = rf.read()
            with open(rtos_8c4g, "rb") as bf:
                rtos_bytes = bf.read()
            if ramfs_bytes not in rtos_bytes:
                out.append(
                    "stale 8c4g rtos.bin does not embed current %s (run make prepare-8c4g)"
                    % ramfs)
    if tag == "elf":
        for p in (env.elf, env.rtos_bin, env.guest2):
            if not os.path.exists(p):
                out.append("missing %s (run make)" % p)
    if tag in ("linux", "linux-udp"):
        if not os.path.exists(env.linux_img):
            out.append("missing Linux Image %s (scripts/build/build-linux.sh)"
                       % env.linux_img)
        if not os.path.exists(env.initramfs):
            out.append("missing initramfs %s (scripts/build/build-initramfs.sh)"
                       % env.initramfs)
        else:
            cmd = [sys.executable, os.path.join(REPO, "tools/image/check_initramfs.py"),
                   env.initramfs]
            if tag == "linux-udp":
                cmd.append("--udp")
            result = subprocess.run(cmd, capture_output=True, text=True)
            if result.returncode:
                out.append(result.stderr.strip() or "invalid initramfs")
    if tag == "busybox":
        bb_ok = os.path.isfile(env.busybox) and os.path.getsize(env.busybox) > 0
        if not bb_ok:
            out.append("missing musl busybox %s (run make prepare-smoke && make)"
                       % env.busybox)
        ramfs = getattr(env, "ramfs", "")
        if ramfs:
            if not os.path.isfile(ramfs) or os.path.getsize(ramfs) == 0:
                out.append("missing packed ramfs %s (run make to pack busybox into rtos.bin)"
                           % ramfs)
            else:
                with open(ramfs, "rb") as rf:
                    ramfs_bytes = rf.read()
                try:
                    embedded_bb = _read_cpio_newc_member(ramfs, "bin/busybox")
                except ValueError:
                    out.append("invalid ramfs cpio %s (run make)" % ramfs)
                else:
                    if not embedded_bb:
                        out.append("ramfs %s lacks bin/busybox (run make prepare-smoke && make)"
                                   % ramfs)
                    elif bb_ok:
                        with open(env.busybox, "rb") as bf:
                            disk_bb = bf.read()
                        if embedded_bb != disk_bb:
                            out.append("stale ramfs %s does not match %s (run make to repack rtos.bin)"
                                       % (ramfs, env.busybox))
                rtos_bin = getattr(env, "rtos_bin", "")
                if rtos_bin and os.path.isfile(rtos_bin) and os.path.getsize(rtos_bin) > 0:
                    with open(rtos_bin, "rb") as bf:
                        rtos_bytes = bf.read()
                    if ramfs_bytes not in rtos_bytes:
                        out.append("stale rtos.bin %s does not embed current %s (run make to relink rtos.bin)"
                                   % (rtos_bin, ramfs))
    if tag == "yocto":
        poky = os.getenv("ESHINE_POKY_DIR") or os.path.join(env.work, "poky")
        build = os.getenv("ESHINE_YOCTO_BUILD") or os.path.join(env.work, "yocto-build")
        if not os.path.exists(os.path.join(poky, "bitbake")):
            out.append("missing poky/bitbake (scripts/build/setup-yocto.sh)")
        if not all(os.path.isfile(os.path.join(build, "conf", name))
                   for name in ("local.conf", "bblayers.conf")):
            out.append("missing yocto build tree (scripts/build/setup-yocto.sh)")
    if tag == "docker":
        for p in ("docker/Dockerfile.build", "docker/check-toolchain.sh",
                  "3rd/manifest.yaml", "scripts/container.sh", "scripts/build/docker-build.sh",
                  "scripts/release/make-release.sh"):
            if not os.path.exists(os.path.join(env.repo, p)):
                out.append("missing %s" % p)
    return out


def which_artifacts(gate_artifacts) -> list[str]:
    return sorted(set(gate_artifacts) - {"elf", "none"})
