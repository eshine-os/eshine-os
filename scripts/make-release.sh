#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
#
# 站六十三:发布镜像 tar——在隔离 staging 树从受控源码 + 白名单构建四件 +
# run 入口 + 工件账 + 合规面(LICENSE/LICENSING.md/NOTICE/LICENSES/
# 3rd/notices) + 对应源码包,组装 release/eshine-os-<ver>/ 打成
# release/eshine-os-<ver>.tar.gz。发布=可解包即靴:run.sh 直起 QEMU,
# 自靴判据(脚本尾部)在解包现场重演 musl hello 全链。
#
# 退出面:0=发布件+自靴绿;1=构建红;2=发布件红;3=自靴红。
# 用法:bash scripts/make-release.sh
set -e
REPO="$(cd "$(dirname "$0")/.." && pwd)"
. "$REPO/scripts/env.sh"
VER="$(cat "$REPO/VERSION")"
OUT="$REPO/release"
ALLOWLIST_REL="tools/ramfs-release.allowlist"
STAGE="$(mktemp -d "$ESHINE_TMP_DIR/release-XXXXXX")"
trap 'rm -rf "$STAGE"' EXIT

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
        --exclude='.git' --exclude='.work' --exclude='release' \
        --exclude='*.o' --exclude='*.d' --exclude='*.elf' --exclude='*.bin' \
        --exclude='rtos/ramfs.cpio' --exclude='tools/ramfs/bin/busybox' \
        -cf - . | tar -C "$SRC" -xf -
    tar -C "$STAGE" --transform="s|^src|eshine-os-$VER|" -czf "$SRC_TAR" src
fi

echo "== isolated build (3rd x3 + make demos + make -B with allowlist) =="
quiet() { local log="$1"; shift; "$@" > "$log" 2>&1 || {
    echo "== $1 failed, tail $log =="; tail -20 "$log"; exit 1; }; }
(
    cd "$SRC"
    quiet "$ESHINE_LOG_DIR/release-musl.log" bash tools/build-musl.sh
    quiet "$ESHINE_LOG_DIR/release-cjson.log" bash tools/build-cjson.sh
    quiet "$ESHINE_LOG_DIR/release-zlib.log" bash tools/build-zlib.sh
    quiet "$ESHINE_LOG_DIR/release-demos.log" make demos
    quiet "$ESHINE_LOG_DIR/release-make.log" \
        make RAMFS_ALLOWLIST="$ALLOWLIST_REL" -B
)
grep -qE "warning:|error:" "$ESHINE_LOG_DIR/release-make.log" && {
    echo "build not clean (warnings/errors in make -B)" >&2; exit 1; }

echo "== verify allowlisted ramfs and embedded bytes =="
python3 - "$SRC/$ALLOWLIST_REL" "$SRC/rtos/ramfs.cpio" "$SRC/rtos.bin" <<'PYEOF'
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

echo "== assemble release/eshine-os-$VER =="
IMG="$OUT/eshine-os-$VER"
rm -rf "$IMG"
install -d "$IMG/boot" "$IMG/LICENSES" "$IMG/3rd/notices" "$IMG/source"
install -m 0644 "$SRC/eshine.elf" "$SRC/rtos.bin" "$SRC/guest2.bin" "$IMG/boot/"
install -m 0644 "$SRC/rtos/ramfs.cpio" "$IMG/boot/eshine-ramfs.cpio"
install -m 0644 "$SRC/LICENSE" "$SRC/LICENSING.md" "$SRC/NOTICE" "$IMG/"
install -m 0644 "$SRC/$ALLOWLIST_REL" "$IMG/ramfs-release.allowlist"
install -m 0644 "$SRC"/LICENSES/*.txt "$IMG/LICENSES/"
install -m 0644 "$SRC"/3rd/notices/*.txt "$IMG/3rd/notices/"
install -m 0644 "$SRC_TAR" "$IMG/source/eshine-os-$VER-src.tar.gz"

# 工件账:版本+提交+四件 sha256+载荷许可+ramfs清单+对应源码(站 61/63 发布面)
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

# run 入口:站 61 eshine-image.bb 同形(启动参数=机器定义单一事实源
# eshine-qemu-a57-type1.conf 的镜像面;串口 socket 路径可入参)。
cat > "$IMG/run.sh" <<'RUNEOF'
#!/bin/sh
# eshine-os release boot entry (station 63; params mirror the machine
# definition meta-eshine/conf/machine/eshine-qemu-a57-type1.conf).
# Usage: ./run.sh [serial-socket-path]
set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
SOCK="${1:-$DIR/eshine-release.sock}"
rm -f "$SOCK"
exec "${ESHINE_QEMU:-qemu-system-aarch64}" \
    -M virt,virtualization=on,gic-version=3 \
    -cpu cortex-a57 -m 512 -smp 4 \
    -display none -monitor none \
    -kernel "$DIR/boot/eshine.elf" \
    -device loader,file="$DIR/boot/rtos.bin",addr=0x50000000,force-raw=on \
    -device loader,file="$DIR/boot/guest2.bin",addr=0x51000000,force-raw=on \
    -chardev socket,id=ser0,path="$SOCK",server=on,wait=on \
    -serial chardev:ser0
RUNEOF
chmod 0755 "$IMG/run.sh"

echo "== pack release/eshine-os-$VER.tar.gz =="
rm -f "$OUT/eshine-os-$VER.tar.gz"
tar -czf "$OUT/eshine-os-$VER.tar.gz" -C "$OUT" "eshine-os-$VER"
[ -s "$OUT/eshine-os-$VER.tar.gz" ] || { echo "tar missing" >&2; exit 2; }

echo "== boot smoke from the packed release (unpack to a fresh dir) =="
BOOT="$STAGE/unpack"
mkdir -p "$BOOT"
tar -xzf "$OUT/eshine-os-$VER.tar.gz" -C "$BOOT"
python3 - "$BOOT/eshine-os-$VER" <<'PYEOF'
import socket, subprocess, sys, time

img = sys.argv[1]
run = img + "/run.sh"
sock_path = img + "/eshine-release.sock"
q = subprocess.Popen([run, sock_path], stdout=subprocess.DEVNULL,
                     stderr=subprocess.DEVNULL)
try:
    dl = time.time() + 30
    s = None
    while time.time() < dl and s is None:
        try:
            s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            s.connect(sock_path)
        except OSError:
            if s:
                s.close()
            s = None
            time.sleep(0.2)
    if s is None:
        print("release boot: serial socket never came up", file=sys.stderr)
        sys.exit(3)
    s.settimeout(1.0)
    buf = b""
    def read_until(needle, tmo):
        global buf
        dl2 = time.time() + tmo
        while needle not in buf:
            if time.time() > dl2:
                raise AssertionError("release boot: %r not found; tail=%r"
                                     % (needle, buf[-250:]))
            try:
                d = s.recv(4096)
                if d:
                    buf += d
            except socket.timeout:
                pass
    read_until(b"hypervisor> ", 30)
    s.sendall(b"vmcreate 0\n")
    read_until(b"vm0: CREATED", 15)
    s.sendall(b"vmrun 0\n")
    read_until(b"rtos: up", 30)
    s.sendall(b"vmconsole 0\n")
    read_until(b"console -> vm", 10)
    s.sendall(b"\n")
    read_until(b"rtos> ", 20)
    s.sendall(b"run /bin/hello\n")
    read_until(b"musl: hello from /bin/hello", 60)
    s.close()
finally:
    q.terminate()
    try:
        q.wait(5)
    except subprocess.TimeoutExpired:
        q.kill()
print("release: unpacked tar boots end-to-end (musl hello) — RELEASE OK")
PYEOF

echo "release: $OUT/eshine-os-$VER.tar.gz"
