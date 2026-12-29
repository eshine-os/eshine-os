#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
# Boot the extracted archive to catch missing release files.
set -euo pipefail
REPO="$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd)"
. "$REPO/scripts/lib/work-paths.sh"
VER="$(cat "$REPO/VERSION")"
OUT="$REPO/release"
ALLOWLIST_REL="tools/ramfs-release.allowlist"
mkdir -p -- "$OUT"
STAGE="$(mktemp -d -- "$ESHINE_TMP_DIR/release-XXXXXX")"
PUB_STAGE="$(mktemp -d -- "$OUT/.release-stage.XXXXXX")"
trap 'rm -rf -- "$STAGE" "$PUB_STAGE"' EXIT

SRC="$STAGE/src"
SRC_TAR="$STAGE/eshine-os-$VER-src.tar.gz"
mkdir -p "$SRC"

if git -C "$REPO" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
    COMMIT_SHA="$(git -C "$REPO" rev-parse --short HEAD)"
    git -C "$REPO" archive --format=tar HEAD | tar -x -C "$SRC"
    git -C "$REPO" archive --format=tar.gz --prefix="eshine-os-$VER/" \
        -o "$SRC_TAR" HEAD
else
    COMMIT_SHA="snapshot"
    tar -C "$REPO" \
        --exclude='./build' --exclude='.git' --exclude='.work' --exclude='release' \
        --exclude='*.o' --exclude='*.d' --exclude='*.elf' --exclude='*.bin' \
        --exclude='rtos/ramfs.cpio' --exclude='tools/ramfs/bin/busybox' \
        --exclude='tools/ramfs/bin/rtctl' --exclude='tools/ramfs/bin/rttest' \
        -cf - . | tar -C "$SRC" -xf -
    tar -C "$STAGE" --transform="s|^src|eshine-os-$VER|" -czf "$SRC_TAR" src
fi

echo "== isolated build (3rd x3 + make demos + make -B with allowlist) =="
quiet() { local log="$1"; shift; "$@" > "$log" 2>&1 || {
    echo "== $1 failed, tail $log =="; tail -20 "$log"; exit 1; }; }
(
    cd "$SRC"
    quiet "$ESHINE_LOG_DIR/release-musl.log" bash tools/deps/build-musl.sh
    quiet "$ESHINE_LOG_DIR/release-cjson.log" bash tools/deps/build-cjson.sh
    quiet "$ESHINE_LOG_DIR/release-zlib.log" bash tools/deps/build-zlib.sh
    quiet "$ESHINE_LOG_DIR/release-demos.log" make demos
    quiet "$ESHINE_LOG_DIR/release-make.log" \
        make ESHINE_PROFILE=4c RAMFS_ALLOWLIST="$ALLOWLIST_REL" -B
)
grep -qE "warning:|error:" "$ESHINE_LOG_DIR/release-make.log" && {
    echo "build not clean (warnings/errors in make -B)" >&2; exit 1; }

echo "== verify allowlisted ramfs and embedded bytes =="
python3 - "$SRC/$ALLOWLIST_REL" "$SRC/build/qemu_virt/4c/ramfs.cpio" "$SRC/rtos.bin" <<'PYEOF'
import subprocess, sys

allow_path, cpio_path, rtos_path = sys.argv[1:4]
expected = sorted(
    ln.strip() for ln in open(allow_path, encoding="utf-8")
    if ln.strip() and not ln.strip().startswith("#")
)
out = subprocess.check_output(
    ["cpio", "-it", "--quiet"], stdin=open(cpio_path, "rb"), text=True
)
actual = sorted(ln.strip() for ln in out.splitlines() if ln.strip())
if actual != expected:
    sys.stderr.write(f"ramfs mismatch: expected={expected}, actual={actual}\n")
    sys.exit(2)
if any("busybox" in x for x in actual):
    sys.stderr.write("busybox leaked into release ramfs\n")
    sys.exit(2)
cpio_bytes = open(cpio_path, "rb").read()
rtos_bytes = open(rtos_path, "rb").read()
if not cpio_bytes or cpio_bytes not in rtos_bytes:
    sys.stderr.write("eshine-ramfs.cpio bytes not embedded in rtos.bin\n")
    sys.exit(2)
PYEOF

echo "== assemble staged release/eshine-os-$VER =="
IMG="$PUB_STAGE/eshine-os-$VER"
install -d "$IMG/boot" "$IMG/LICENSES" "$IMG/3rd/notices" "$IMG/source"
install -m 0644 "$SRC/eshine.elf" "$SRC/rtos.bin" "$SRC/guest2.bin" "$IMG/boot/"
install -m 0644 "$SRC/build/qemu_virt/4c/ramfs.cpio" "$IMG/boot/eshine-ramfs.cpio"
install -m 0644 "$SRC/LICENSE" "$SRC/LICENSING.md" "$SRC/NOTICE" "$IMG/"
install -m 0644 "$SRC/$ALLOWLIST_REL" "$IMG/ramfs-release.allowlist"
install -m 0644 "$SRC"/LICENSES/*.txt "$IMG/LICENSES/"
install -m 0644 "$SRC"/3rd/notices/*.txt "$IMG/3rd/notices/"
install -m 0644 "$SRC_TAR" "$IMG/source/eshine-os-$VER-src.tar.gz"

python3 - "$IMG" "$VER" "$COMMIT_SHA" <<'PYEOF'
import hashlib, json, os, sys

img, ver, commit_sha = sys.argv[1:4]
def sha256(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()

artifacts = []
for name in ("eshine.elf", "rtos.bin", "guest2.bin", "eshine-ramfs.cpio"):
    artifacts.append({
        "name": name,
        "sha256": sha256(os.path.join(img, "boot", name)),
    })

allow = [
    ln.strip() for ln in open(os.path.join(img, "ramfs-release.allowlist"), encoding="utf-8")
    if ln.strip() and not ln.strip().startswith("#")
]
src_rel = f"source/eshine-os-{ver}-src.tar.gz"
manifest = {
    "version": ver,
    "commit": commit_sha,
    "machine": "eshine-qemu-a57-type1",
    "artifacts": artifacts,
    "ramfs_members": allow,
    "payload_licenses": {
        "eshine.elf": "GPL-2.0-only",
        "rtos.bin": "GPL-2.0-only (embeds eshine-ramfs.cpio)",
        "guest2.bin": "BSD-2-Clause",
        "eshine-ramfs.cpio": "BSD-2-Clause AND MIT AND Zlib",
    },
    "corresponding_source": {
        "path": src_rel,
        "sha256": sha256(os.path.join(img, src_rel)),
    },
}
with open(os.path.join(img, "manifest.json"), "w", encoding="utf-8") as f:
    json.dump(manifest, f, indent=2)
    f.write("\n")
PYEOF

# Bake the isolated build's loader values into the standalone launcher.
{
    read -r machine
    read -r rtos guest _ _
} < "$SRC/build/qemu_virt/4c/resources/qemu.args"
cat > "$IMG/run.sh" <<'RUNEOF'
#!/bin/sh
# Usage: ./run.sh [serial-socket-path]
set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
SOCK="${1:-$DIR/eshine-release.sock}"
rm -f "$SOCK"
exec "${ESHINE_QEMU:-qemu-system-aarch64}" \
    -M virt,virtualization=on,gic-version=3 \
    @machine@ \
    -nic none -display none -monitor none \
    -kernel "$DIR/boot/eshine.elf" \
    -device loader,file="$DIR/boot/rtos.bin",addr=@rtos@,force-raw=on \
    -device loader,file="$DIR/boot/guest2.bin",addr=@guest@,force-raw=on \
    -chardev socket,id=ser0,path="$SOCK",server=on,wait=on \
    -serial chardev:ser0
RUNEOF
sed -i "s/@machine@/$machine/;s/@rtos@/$rtos/;s/@guest@/$guest/" "$IMG/run.sh"
chmod 0755 "$IMG/run.sh"

echo "== pack staged release/eshine-os-$VER.tar.gz =="
TAR_STAGE="$PUB_STAGE/eshine-os-$VER.tar.gz"
tar -czf "$TAR_STAGE" -C "$PUB_STAGE" "eshine-os-$VER"
[ -s "$TAR_STAGE" ] || { echo "tar missing" >&2; exit 2; }

echo "== boot smoke from the packed release (unpack to a fresh dir) =="
BOOT="$STAGE/unpack"
mkdir -p "$BOOT"
tar -xzf "$TAR_STAGE" -C "$BOOT"
PYTHONPATH="$REPO/tools/verify" python3 - "$BOOT/eshine-os-$VER" "$ESHINE_LOG_DIR/release-boot.log" <<'PYEOF'
import sys

from gatesuite.session import QemuSession

img, log_path = sys.argv[1:3]
run = img + "/run.sh"
sock_path = img + "/eshine-release.sock"
session = QemuSession([run, sock_path], sock_path, log_path, name="release-boot")
try:
    session.start(b"hypervisor> ", connect_timeout_s=30.0, banner_timeout_s=30.0, retries=1)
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
print("release: unpacked tar boots end-to-end (musl hello) — RELEASE OK")
PYEOF

echo "== publish verified release into $OUT =="
mv -f -- "$TAR_STAGE" "$OUT/eshine-os-$VER.tar.gz"
OLD_IMG=""
if [ -e "$OUT/eshine-os-$VER" ]; then
    OLD_IMG="$PUB_STAGE/old-eshine-os-$VER"
    mv -- "$OUT/eshine-os-$VER" "$OLD_IMG"
fi
mv -- "$IMG" "$OUT/eshine-os-$VER"
echo "release: $OUT/eshine-os-$VER.tar.gz"
