# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Create and check the shared 4c recovery image layout."""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile

MACHINE = "eshine-qemu-a57-type1"
LICENSES = {
    "eshine.elf": "GPL-2.0-only",
    "rtos.bin": "GPL-2.0-only (embeds eshine-ramfs.cpio)",
    "guest2.bin": "BSD-2-Clause",
    "eshine-ramfs.cpio": "BSD-2-Clause AND MIT AND Zlib",
}


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def manifest(img, version, commit):
    boot = img / "boot"
    if {p.name for p in boot.iterdir()} != set(LICENSES):
        raise ValueError("unexpected boot artifact set")
    allow = [s.strip() for s in (img / "ramfs-release.allowlist").read_text().splitlines()
             if s.strip() and not s.strip().startswith("#")]
    data = (boot / "eshine-ramfs.cpio").read_bytes()
    if not data or data not in (boot / "rtos.bin").read_bytes():
        raise ValueError("RAMFS missing from rtos.bin")
    members = subprocess.check_output(["cpio", "-it", "--quiet"], input=data).decode().splitlines()
    if sorted(members) != sorted(allow) or any("busybox" in x for x in members):
        raise ValueError(f"RAMFS mismatch: {members} expected {allow}")
    src = f"source/eshine-os-{version}-src.tar.gz"
    if set((img / "source").iterdir()) != {img / src}:
        raise ValueError("unexpected source artifact set")
    return dict(version=version, commit=commit, machine=MACHINE, ramfs_members=allow,
                artifacts=[dict(name=n, sha256=sha(boot / n)) for n in LICENSES],
                payload_licenses=LICENSES,
                corresponding_source=dict(path=src, sha256=sha(img / src)))


def verify(img, repo):
    version = (repo / "VERSION").read_text().strip().split("-")[0]
    commit = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=repo, text=True).strip()
    expected = manifest(img, version, commit)
    if json.loads((img / "manifest.json").read_text()) != expected:
        raise ValueError("release manifest differs from deployed artifacts or source")
    if (img / "ramfs-release.allowlist").read_bytes() != (repo / "tools/ramfs-release.allowlist").read_bytes():
        raise ValueError("release allowlist differs from repository")
    archive = subprocess.check_output(["git", "archive", "--format=tar.gz",
                                       f"--prefix=eshine-os-{version}/", commit], cwd=repo)
    if hashlib.sha256(archive).hexdigest() != expected["corresponding_source"]["sha256"]:
        raise ValueError("source archive differs from HEAD")


def assemble(root, img, archive, version, commit, *machine):
    yocto = bool(machine)
    if yocto:
        with tarfile.open(archive) as source:
            commit = source.pax_headers["comment"]
    compliance = root / "compliance" if yocto else root
    build = root / "build/qemu_virt/4c"
    args = root / "eshine-qemu.args" if yocto else build / "resources/qemu.args"
    flags, addresses, *_ = args.read_text().splitlines()
    flag, cpu, memflag, memory, smpflag, cpus = flags.split()
    rtos, guest, _, _ = addresses.split()
    model = "virt,virtualization=on,gic-version=3"
    if (flag, memflag, smpflag) != ("-cpu", "-m", "-smp") or (
            yocto and machine != (MACHINE, model, cpu, memory, cpus, rtos, guest)):
        raise ValueError("machine conflicts with qemu.args")
    for directory in ("boot", "source", "LICENSES", "3rd/notices"):
        (img / directory).mkdir(parents=True, exist_ok=True)
    for name in LICENSES:
        src = root / name
        if not yocto and name == "eshine-ramfs.cpio":
            src = build / "ramfs.cpio"
        shutil.copyfile(src, img / "boot" / name)
    for name in ("LICENSE", "LICENSING.md", "NOTICE"):
        shutil.copyfile(compliance / name, img / name)
    for directory in ("LICENSES", "3rd/notices"):
        for path in (compliance / directory).glob("*.txt"):
            shutil.copyfile(path, img / directory / path.name)
    shutil.copyfile((compliance if yocto else root / "tools") / "ramfs-release.allowlist",
                    img / "ramfs-release.allowlist")
    shutil.copyfile(archive, img / f"source/eshine-os-{version}-src.tar.gz")
    (img / "manifest.json").write_text(json.dumps(manifest(img, version, commit), indent=2) + "\n")
    launcher = img / "run.sh"
    launcher.write_text(f'''#!/bin/sh
# Usage: ./run.sh [serial-socket-path]
set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
SOCK="${{1:-$DIR/eshine-release.sock}}"
if [ -S "$SOCK" ]; then rm -f -- "$SOCK"; fi
exec "${{ESHINE_QEMU:-qemu-system-aarch64}}" -M {model} {flags} \\
    -nic none -display none -monitor none -kernel "$DIR/boot/eshine.elf" \\
    -device loader,file="$DIR/boot/rtos.bin",addr={rtos},force-raw=on \\
    -device loader,file="$DIR/boot/guest2.bin",addr={guest},force-raw=on \\
    -chardev socket,id=ser0,path="$SOCK",server=on,wait=on -serial chardev:ser0
''')
    launcher.chmod(0o755)


if __name__ == "__main__":
    if sys.argv[1] == "--verify":
        verify(Path(sys.argv[2]), Path(sys.argv[3]))
    else:
        assemble(Path(sys.argv[1]), Path(sys.argv[2]), *sys.argv[3:])
