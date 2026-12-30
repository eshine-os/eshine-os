# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Default 8c4g image, independent Linux roots and concurrent RT progress."""

import hashlib
from pathlib import Path
import re
import subprocess

from .. import recipes
from ..registry import gate
from .hrtimer import gate_rtos_hrtimer_subtick


@gate("72.linux.full_userland", "8c4g loader slots and full glibc userland",
      fixture=None, suites=("green", "8c4g"), artifacts=("8c4g",),
      timeout_note="in-process image and manifest inspection; no unified runner cap")
def full_userland(ctx):
    env = ctx.env
    build = Path(env.repo, "build/qemu_virt/8c4g")
    linux = Path(env.full_linux_dir)
    image = linux / "full.cpio"
    rt = linux / "linux-6.6-rt15/arch/arm64/boot/Image"
    machine, loads, limits = (build / "resources/qemu.args").read_text().splitlines()
    args = machine.split()
    assert args[args.index("-smp") + 1] == "8" and args[args.index("-m") + 1] == "4096"
    assert len(set(loads.split())) == 5 and len(limits.split()) == 5
    for path, limit in zip((build / "rtos.bin", rt, image, Path(env.linux_img), image),
                           limits.split()):
        assert 0 < path.stat().st_size <= int(limit), path
    assert image.stat().st_size == 64 * 1024**2
    with image.open("rb") as archive:
        files = subprocess.check_output(["cpio", "-it", "--quiet"],
                                        stdin=archive, text=True).splitlines()
        files = [name.removeprefix("./") for name in files]
        for name in ("init", "sbin/init", "sbin/syslogd", "etc/inittab", "etc/init.d/rcS",
                     "bin/sh", "bin/busybox", "bin/hello", "bin/udpdemo", "bin/rt-period",
                     "usr/bin/chrt", "lib/ld-linux-aarch64.so.1", "lib/libc.so.6"):
            assert files.count(name) == 1, name
        def read_entry(name):
            archive.seek(0)
            return subprocess.check_output(["cpio", "-i", "--quiet", "--to-stdout", name],
                                           stdin=archive)

        runtime = read_entry("etc/glibc-runtime").decode().splitlines()
        assert runtime[0].startswith("# GNU C Library ")
        assert runtime[0][2:].encode() in read_entry("lib/libc.so.6")
        expected = sorted(n for n in files if n.startswith("lib/") and ".so" in n)
        expected.append("etc/glibc-copyright")
        assert len(runtime) == 1 + len(expected)
        for name, record in zip(expected, runtime[1:]):
            data = read_entry(name)
            assert data and record == hashlib.sha256(data).hexdigest() + "  " + name, name

        for name in ("bin/busybox", "bin/rt-period", "bin/hello", "bin/udpdemo"):
            data = read_entry(name)
            assert data[:5] == b"\x7fELF\x02" and data[18:20] == b"\xb7\x00", name
            if name in ("bin/hello", "bin/udpdemo"):
                assert data == (Path(env.repo, "tools/ramfs") / name).read_bytes(), name
            else:
                assert b"/lib/ld-linux-aarch64.so.1" in data, name


def host(s, command, marker):
    start = s.mark()
    s.send(command + "\n")
    s.expect(marker, 90, start=start)
    return bytes(s.buf[start:])


def boot(s):
    for vm in range(3):
        host(s, f"vmcreate {vm}", f"vm{vm}: CREATED")
        out = host(s, f"vmrun {vm}", "Linux userland ready" if vm else "rtos: up")
        if vm:
            for marker in (b"/1048576K available", b"Brought up 1 node, 2 CPUs"):
                assert marker in out, (vm, marker)


def shell(s, command):
    # Split the marker so a terminal echo cannot satisfy the assertion.
    start = s.mark()
    s.send_guest(command + "; echo CHECK-$?-'END'\n")
    s.expect("-END\r", 30, start=start)
    out = bytes(s.buf[start:]).replace(b"\r", b"")
    assert b"CHECK-0-END\n" in out, out
    return out


def running(s):
    out = host(s, "vmstat", "hypervisor> ")
    for vm in range(3):
        assert f"[{vm}] VM_RUNNING".encode() in out, out
    assert not re.search(rb"Kernel panic|Oops:|BUG:|Unhandled fault|Synchronous Abort", s.buf)


@gate("73.linux.dual_boot", "Two Linux SMP guests with independent full roots",
      fixture="8c4g", suites=("green", "8c4g"), artifacts=(), timeout_s=300)
def dual_boot(ctx):
    s = ctx.s
    boot(s)
    for vm in (1, 2, 1):
        recipes.attach_vm(s, vm, "# ")
        shell(s, "test $(cat /proc/1/comm) = init && pidof syslogd && test -c /dev/null")
        shell(s, "test $(busybox --list | wc -l) -ge 400 && test -d /sys/kernel")
        assert b"musl: hello from /bin/hello" in shell(s, "/bin/hello")
        shell(s, f"test ! -e /tmp/id{3-vm} && echo {vm} >/tmp/id{vm}")
        recipes.escape_pump(s)
    running(s)


def ticks(s):
    out = shell(s, """awk '{print "ticks", $14+$15}' /proc/$a/stat /proc/$b/stat""")
    values = list(map(int, re.findall(rb"^ticks (\d+)$", out, re.M)))
    assert len(values) == 2, out
    return values


def start_workers(s):
    shell(s, "yes >/dev/null & a=$!; yes >/dev/null & b=$!; kill -0 $a $b")


@gate("74.rt.dual_domain", "VM0 hrtimer and VM1 FIFO under VM2 CPU load",
      fixture="8c4g", suites=("green", "8c4g"), artifacts=(), timeout_s=300, weight=5, timing=True)
def dual_domain(ctx):
    s = ctx.s
    boot(s)
    recipes.attach_vm(s, 2, "# ")
    shell(s, "test $(uname -r) = 6.6.0 && test ! -e /sys/kernel/realtime")
    start_workers(s)
    recipes.escape_pump(s)

    recipes.attach_vm(s, 1, "# ")
    shell(s, "test $(uname -r) = 6.6.0-rt15 && test $(cat /sys/kernel/realtime) = 1")
    shell(s, "chrt -f 50 rt-period >/tmp/rt & p=$!")
    first = shell(s, "head -1 /tmp/rt; wc -l </tmp/rt")
    assert re.search(rb"^FIFO50 \d+\n", first, re.M), first
    count = int(re.search(rb"^(\d+)$", first, re.M)[1])
    assert count > 1
    recipes.escape_pump(s)

    # Bracket the VM0 test with CPU counters while the FIFO probe is live.
    recipes.attach_vm(s, 2, "# ")
    before = ticks(s)
    recipes.escape_pump(s)
    recipes.attach_vm(s, 0, "ash> ")
    gate_rtos_hrtimer_subtick(ctx)
    recipes.escape_pump(s)
    recipes.attach_vm(s, 2, "# ")
    after = ticks(s)
    assert all(y > x for x, y in zip(before, after)), (before, after)
    recipes.escape_pump(s)

    recipes.attach_vm(s, 1, "# ")
    shell(s, "kill $p && wait $p; test $? = 143")
    out = shell(s, "tail -100 /tmp/rt")
    rows = re.findall(rb"^(\d+) (\d+)$", out, re.M)
    assert len(rows) == 100 and int(rows[-1][0]) >= count + 99, out
    assert [int(i) for i, _ in rows] == list(range(int(rows[0][0]), int(rows[0][0]) + 100))
    ns = sorted(int(row[1]) for row in rows)
    print("VM1 wake lateness ns: min=%d avg=%d p95=%d p99=%d max=%d missed=%d"
          % (ns[0], sum(ns)//100, ns[94], ns[98], ns[-1], sum(n//10000000 for n in ns)))
    recipes.escape_pump(s)

    recipes.attach_vm(s, 2, "# ")
    shell(s, "kill $a && wait $a; test $? = 143")
    shell(s, "kill $b && wait $b; test $? = 143")
    recipes.escape_pump(s)
    running(s)
