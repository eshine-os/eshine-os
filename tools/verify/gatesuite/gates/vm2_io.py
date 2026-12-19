# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""VM2 physical I/O with per-boot transports and a disposable raw disk."""

from contextlib import contextmanager
from pathlib import Path
import secrets
import tempfile

from .. import recipes
from ..registry import gate
from ..session import QemuSession
from .linux import _line


@contextmanager
def _boot(env, name, extra, *, private=False):
    tag = name + "-" + secrets.token_hex(4)
    sock = str(Path(env.run_dir) / (tag + ".sock"))
    log = str(Path(env.log_dir) / (tag + ".log"))
    args = recipes.qemu_args(env, sock)
    args += ["-global", "virtio-mmio.force-legacy=true", *extra]
    with QemuSession(args, sock, log, tag) as s:
        s.start(env.banner, retries=1)
        recipes.boot_host(s, env)
        if private:
            p = _line(s, "vmnet on")
            s.expect("vmnet: private link enabled", 15, start=p)
            recipes.vm0_ready(s, env, attach=False)
        recipes.vm2_ready(s, env)
        yield s
        for error in (b"Oops:", b"Kernel panic", b"blk IOERR", b"external RX invalid",
                      b"external TX dropped", b"virtio host timeout"):
            if error in s.buf:
                raise AssertionError(f"{error!r} in {tag}")


def _check(s, command, expected):
    p = _line(s, command)
    s.expect("~ # ", 30, start=p)
    output = s.buf[p:].replace(b"\r", b"").decode(errors="replace")
    if expected not in output.splitlines():
        raise AssertionError(f"missing {expected!r} in {output[-600:]!r}")


@gate("64.linux.blk_persist", "VM2 partition survives a cold boot",
      fixture=None, artifacts=("elf", "linux"), isolated=True, weight=30)
def blk_persist(ctx):
    token = secrets.token_hex(12)
    with tempfile.TemporaryDirectory(dir=ctx.env.run_dir) as tmp:
        disk = Path(tmp) / "vm2.raw"
        with disk.open("wb") as f:
            f.truncate(6 << 20)
        args = ["-drive", f"if=none,id=d,format=raw,cache=writethrough,file={disk}",
                "-device", "virtio-blk-device,drive=d"]
        with _boot(ctx.env, "blk-write", args) as s:
            _check(s, "mount -t devtmpfs devtmpfs /dev && echo mounted", "mounted")
            _check(s, "cat /sys/block/vda/size", "8192")
            _check(s, f"echo {token} >/dev/vda && busybox sync && echo saved", "saved")
        raw = disk.read_bytes()
        if (raw[:1 << 20].strip(b"\0") or raw[5 << 20:].strip(b"\0") or
                not raw[1 << 20:].startswith(token.encode() + b"\n")):
            raise AssertionError("partition offset or guard mismatch")
        with _boot(ctx.env, "blk-read", args) as s:
            _check(s, "mount -t devtmpfs devtmpfs /dev && echo mounted", "mounted")
            _check(s, "read value </dev/vda && echo $value", token)


@gate("65.linux.ext_net_isolation", "external gateway replies, private NIC stays idle",
      fixture=None, artifacts=("elf", "linux"), isolated=True, weight=20)
def ext_net(ctx):
    args = ["-netdev", "user,id=wan", "-device",
            "virtio-net-device,netdev=wan,mac=52:54:00:12:34:56"]
    with _boot(ctx.env, "ext-net", args, private=True) as s:
        _check(s, "cat /sys/class/net/eth0/address", "52:55:0a:00:02:58")
        _check(s, "cat /sys/class/net/eth1/address", "52:54:00:12:34:56")
        _check(s, "ifconfig eth0 up && echo private", "private")
        _check(s, "ifconfig eth1 10.0.2.15 netmask 255.255.255.0 up && echo up", "up")
        _check(s, "ping -c 2 -W 3 10.0.2.2",
               "2 packets transmitted, 2 packets received, 0% packet loss")
        for direction in ("rx", "tx"):
            _check(s, f"cat /sys/class/net/eth0/statistics/{direction}_packets", "0")
