# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Extended EL2 VirtIO devices: virtio-rng, multi-port virtio-console, and virtio-vsock ACL."""

from __future__ import annotations

import re

from .. import recipes
from ..registry import gate
from .linux import _line


def _linux_check(s, command: str, expected: str, timeout_s: float = 30.0) -> str:
    p = _line(s, command)
    s.expect("~ # ", timeout_s, start=p)
    output = s.buf[p:].replace(b"\r", b"").decode(errors="replace")
    if expected not in output.splitlines():
        raise AssertionError(f"missing {expected!r} in {output[-800:]!r}")
    return output


@gate("70.host.virtio_rng_console",
      "virtio-rng entropy (VM0+VM2), multi-port virtio-console I/O, and virtio-vsock fail-closed ACL",
      fixture="host", artifacts=("elf", "linux"), isolated=True,
      weight=25, timeout_s=360.0)
def gate_virtio_rng_console(ctx):
    s = ctx.s

    # 1. EL2 self-test: bounded virtqueue validation, virtio-rng, virtio-console,
    #    and virtio-vsock streaming + fail-closed ACL (allow + default-deny + spoof).
    p = ctx.mark()
    s.send("vdev test\n")
    s.expect("vsock: ACL DENY (default-deny) src=3 dst=5 port=9999", 30.0, start=p)
    s.expect("vsock: ACL DENY (cid-spoof) src=5 dst=3 port=5000", 30.0, start=p)
    s.expect("vdev-test: vq=ok rng=ok con=ok vsock=ok", 30.0, start=p)
    s.expect("hypervisor> ", 30.0, start=p)

    # 2. VM0 RTOS consumes EL2 virtio-rng via WP-03 hardware entropy hook.
    p_vm0 = ctx.mark()
    recipes.vm0_ready(s, ctx.env, attach=False)
    vm0_boot = s.buf[p_vm0:]
    if b"rng: virtio-rng entropy seeded" not in vm0_boot:
        raise AssertionError("VM0 did not seed from virtio-rng: %r" % vm0_boot[-600:])
    if b"RT_RNG_DEGRADED" in vm0_boot:
        raise AssertionError("VM0 fell back to RT_RNG_DEGRADED: %r" % vm0_boot[-600:])

    # 3. VM2 Linux 6.6 consumes virtio-rng (/dev/hwrng) and multi-port virtio-console.
    recipes.vm2_ready(s, ctx.env)
    _linux_check(s, "mount -t devtmpfs devtmpfs /dev && echo dev-ok", "dev-ok")
    _linux_check(s, "cat /sys/class/misc/hw_random/rng_current", "virtio_rng.0")
    _linux_check(
        s,
        "a=$(hexdump -n 16 /dev/hwrng); "
        "b=$(hexdump -n 16 /dev/hwrng); "
        "z=$(hexdump -n 16 /dev/zero); "
        "test -n \"$a\" -a -n \"$b\" -a \"$a\" != \"$b\" -a \"$a\" != \"$z\" && echo hwrng-ok",
        "hwrng-ok",
    )

    _linux_check(
        s,
        "p1=$(ls /dev/vport*p1); "
        "test -c /dev/hvc0 -a -c \"$p1\" && echo vports-ok",
        "vports-ok",
    )
    _linux_check(
        s,
        "echo P0_ISOLATED >/dev/hvc0 && echo P1_ISOLATED >\"$p1\" && echo tx-ok",
        "tx-ok",
    )

    # 4. Escape to host: verify port separation, RNG counters, vsock ACL stats, and push RX.
    recipes.escape_to_host(s)
    p_stat = ctx.mark()
    s.send("vdev stat\n")
    s.expect("vsock: acl_allow=", 30.0, start=p_stat)
    s.expect("hypervisor> ", 30.0, start=p_stat)
    stat_out = s.buf[p_stat:].replace(b"\r", b"").decode(errors="replace")

    if not re.search(r"rng\[vm0\]:.*bytes=([1-9]\d*)", stat_out):
        raise AssertionError("rng[vm0] bytes served == 0:\n%s" % stat_out)
    if not re.search(r"rng\[vm2\]:.*bytes=([1-9]\d*)", stat_out):
        raise AssertionError("rng[vm2] bytes served == 0:\n%s" % stat_out)

    con_vm2_idx = stat_out.find("con[vm2]:")
    if con_vm2_idx < 0:
        raise AssertionError("missing con[vm2] block:\n%s" % stat_out)
    con_vm2 = stat_out[con_vm2_idx:]
    p0_m = re.search(r'port0:[^\n]*buf="([^"]*)"', con_vm2)
    p1_m = re.search(r'port1:[^\n]*buf="([^"]*)"', con_vm2)
    if not p0_m or "P0_ISOLATED" not in p0_m.group(1) or "P1_ISOLATED" in p0_m.group(1):
        raise AssertionError("virtio-console port0 isolation failed:\n%s" % con_vm2)
    if not p1_m or "P1_ISOLATED" not in p1_m.group(1) or "P0_ISOLATED" in p1_m.group(1):
        raise AssertionError("virtio-console port1 isolation failed:\n%s" % con_vm2)

    vs_m = re.search(r"vsock: acl_allow=(\d+) acl_deny=(\d+)", stat_out)
    if not vs_m or int(vs_m.group(1)) < 1 or int(vs_m.group(2)) < 2:
        raise AssertionError("vsock ACL counters unexpected:\n%s" % stat_out)

    p_rx = ctx.mark()
    s.send("vdev con 2 1 HOST_RX_PORT1\n")
    s.expect("vdev: con rx queued", 30.0, start=p_rx)
    s.expect("hypervisor> ", 30.0, start=p_rx)

    # 5. Re-attach to VM2 and verify host->guest RX arrives on port 1.
    recipes.attach_vm(s, 2, "~ # ", pre_sleep_s=0.0, wake_retries=6, timeout_s=60.0)
    _linux_check(s, "read line <\"$p1\" && echo \"rx:$line\"", "rx:HOST_RX_PORT1")

    for err in (b"Oops:", b"Kernel panic"):
        if err in s.buf:
            raise AssertionError(f"{err!r} detected in guest output")
