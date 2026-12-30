# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""VM2 physical I/O with per-boot transports and a disposable raw disk."""

from contextlib import contextmanager
from pathlib import Path
import secrets
import tempfile

from .. import recipes
from ..registry import gate


@contextmanager
def _boot(ctx, phase, extra, *, private=False):
    def make_args(sock):
        return (recipes.qemu_args(ctx.env, sock)
                + ["-global", "virtio-mmio.force-legacy=true", *extra])

    def prepare(s):
        s.start(ctx.env.banner, retries=1)
        recipes.boot_host(s, ctx.env)
        if private:
            p = recipes.console_line(s, "vmnet on")
            s.expect("vmnet: private link enabled", 15, start=p)
            recipes.vm0_ready(s, ctx.env, attach=False)
        recipes.vm2_ready(s, ctx.env)

    with ctx.child_session(phase, make_args, prepare=prepare) as s:
        yield s
        for error in (b"Oops:", b"Kernel panic", b"blk IOERR", b"external RX invalid",
                      b"external TX dropped", b"virtio host timeout"):
            if error in s.buf:
                raise AssertionError(f"{error!r} in {s.name}")


@gate("64.linux.blk_persist", "VM2 partition survives a cold boot",
      fixture=None, artifacts=("elf", "linux"), isolated=True, weight=30,
      timeout_mode="multi_session")
def blk_persist(ctx):
    token = secrets.token_hex(12)
    with tempfile.TemporaryDirectory(dir=ctx.env.run_dir) as tmp:
        disk = Path(tmp) / "vm2.raw"
        with disk.open("wb") as f:
            f.truncate(6 << 20)
        args = ["-drive", f"if=none,id=d,format=raw,cache=writethrough,file={disk}",
                "-device", "virtio-blk-device,drive=d"]
        with _boot(ctx, "blk-write", args) as s:
            recipes.linux_check(s, "mount -t devtmpfs devtmpfs /dev && echo mounted", "mounted")
            recipes.linux_check(s, "cat /sys/block/vda/size", "8192")
            recipes.linux_check(s, f"echo {token} >/dev/vda && busybox sync && echo saved", "saved")
        raw = disk.read_bytes()
        if (raw[:1 << 20].strip(b"\0") or raw[5 << 20:].strip(b"\0") or
                not raw[1 << 20:].startswith(token.encode() + b"\n")):
            raise AssertionError("partition offset or guard mismatch")
        with _boot(ctx, "blk-read", args) as s:
            recipes.linux_check(s, "mount -t devtmpfs devtmpfs /dev && echo mounted", "mounted")
            recipes.linux_check(s, "read value </dev/vda && echo $value", token)


@gate("65.linux.ext_net_isolation", "external gateway replies, private NIC stays idle",
      fixture=None, artifacts=("elf", "linux"), isolated=True, weight=20,
      timeout_mode="multi_session")
def ext_net(ctx):
    args = ["-netdev", "user,id=wan", "-device",
            "virtio-net-device,netdev=wan,mac=52:54:00:12:34:56"]
    with _boot(ctx, "ext-net", args, private=True) as s:
        recipes.linux_check(s, "cat /sys/class/net/eth0/address", "52:55:0a:00:02:58")
        recipes.linux_check(s, "cat /sys/class/net/eth1/address", "52:54:00:12:34:56")
        recipes.linux_check(s, "ifconfig eth0 up && echo private", "private")
        recipes.linux_check(s, "ifconfig eth1 10.0.2.15 netmask 255.255.255.0 up && echo up", "up")
        recipes.linux_check(s, "ping -c 2 -W 3 10.0.2.2",
               "2 packets transmitted, 2 packets received, 0% packet loss")
        for direction in ("rx", "tx"):
            recipes.linux_check(s, f"cat /sys/class/net/eth0/statistics/{direction}_packets", "0")
