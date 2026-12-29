# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""vGIC dynamic LR count, per-vCPU overflow queue + MI (INTID 25), and multi-bank SPIs."""

from __future__ import annotations

import re

from .. import recipes, serial
from ..registry import gate


@gate("66.host.vgic_overflow_spi",
      "Dynamic vGIC LR helpers, >4 concurrent IRQ overflow via MI (INTID 25), and >=128 SPI banks",
      fixture="host", artifacts=("elf",), isolated=True, timeout_s=180.0)
def gate_vgic_overflow_spi(ctx):
    s = ctx.s
    recipes.vm0_ready(s, ctx.env, attach=False)
    recipes.vm1_ready(s, ctx.env)

    p = ctx.mark()
    s.send("vgictest\n")
    s.expect("\nvm1> ", 60.0, start=p)
    out_guest = s.buf[p:]
    lines = out_guest.splitlines()
    for case in ("banks", "overflow", "burst10"):
        if lines.count(f"vgic {case} OK".encode()) != 1:
            raise AssertionError(
                f"vGIC {case} failed: {out_guest[-500:]!r}")
    for err in (b"[EXC]", b"fault:", b"panic"):
        if err in s.buf:
            raise AssertionError(f"unexpected exception {err!r}: {s.buf[-500:]!r}")
    serial.token_echo(s, "VGIC1")

    recipes.escape_to_host(s)
    p = ctx.mark()
    s.send("vgicstat\n")
    s.expect("hypervisor> ", 30.0, start=p)
    out = s.buf[p:]

    hdr = re.search(
        rb"vgic: nr_lrs=(\d+) spi_banks=(\d+) spi_count=(\d+) "
        rb"hcr=0x([0-9a-f]{16}) misr=0x([0-9a-f]{16})",
        out,
    )
    assert hdr, f"missing vgicstat header: {out[-500:]!r}"
    nr_lrs = int(hdr.group(1))
    spi_banks = int(hdr.group(2))
    spi_count = int(hdr.group(3))
    hcr = int(hdr.group(4), 16)
    misr = int(hdr.group(5), 16)

    assert 1 <= nr_lrs <= 16, f"unexpected nr_lrs={nr_lrs}"
    assert spi_banks >= 4 and spi_count >= 128, (
        f"SPI coverage below 128: banks={spi_banks} count={spi_count}")
    assert misr == 0, f"ICH_MISR_EL2 not clear in host mode: {misr:#x}"
    assert (hcr & 0xE) == 0, f"MI enable bits left set in host mode: hcr={hcr:#x}"

    vm1 = re.search(
        rb"vm1\.v0: mi=(\d+) enq=(\d+) peak=(\d+) pend=(\d+) drop=(\d+)",
        out,
    )
    assert vm1, f"missing vm1.v0 vgicstat line: {out[-500:]!r}"
    mi, enq, peak, pend, drop = (int(vm1.group(i)) for i in range(1, 6))
    assert drop == 0, f"vm1.v0 dropped overflow IRQs: drop={drop}"
    assert pend == 0, f"vm1.v0 undrained overflow IRQs: pend={pend}"
    if nr_lrs < 8:
        assert enq >= (8 - nr_lrs) + (10 - nr_lrs), (
            f"expected overflow enqueues for nr_lrs={nr_lrs}: enq={enq}")
        assert peak >= (10 - nr_lrs), (
            f"expected peak overflow depth >= {10 - nr_lrs}: peak={peak}")
        assert 2 <= mi <= 64, (
            f"expected bounded MI refill count (no storm): mi={mi}")

    for vidx in (0, 1):
        vm0 = re.search(
            rb"vm0\.v" + str(vidx).encode() +
            rb": mi=(\d+) enq=(\d+) peak=(\d+) pend=(\d+) drop=(\d+)",
            out,
        )
        assert vm0, f"missing vm0.v{vidx} vgicstat line: {out[-500:]!r}"
        assert int(vm0.group(4)) == 0 and int(vm0.group(5)) == 0, (
            f"vm0.v{vidx} unexpected pend/drop: {vm0.groups()!r}")

    recipes.attach_vm(s, 0, "\r\nash> ", wake_retries=6, timeout_s=60.0)
    serial.token_echo(s, "VGIC0")

    # Keep the original zero-drop checks independent of the saturation probe.
    recipes.escape_to_host(s)
    recipes.attach_vm(s, 1, "\nvm1> ")
    p = ctx.mark()
    s.send("vgicprio\n")
    s.expect("\nvm1> ", 30.0, start=p)
    lines = s.buf[p:].splitlines()
    for case in (b"prio-preempt", b"prio-overflow"):
        assert lines.count(b"vgic " + case + b" OK") == 1, lines

    p = ctx.mark()
    s.send("vgicyield\n")
    s.expect("yielded -> PAUSED", 30.0, start=p)
    p = ctx.mark()
    s.send("vmrun 1\n")
    s.expect("vgic yield-active OK", 30.0, start=p)
    recipes.attach_vm(s, 1, "\nvm1> ")
    p = ctx.mark()
    s.send("vgicdrop\n")
    s.expect("\nvm1> ", 30.0, start=p)
    counts = re.findall(rb"vgic drop-probe seen=(\d+) total=72", s.buf[p:])
    assert len(counts) == 1, s.buf[p:]
    seen = int(counts[0])
    recipes.escape_to_host(s)
    p = ctx.mark()
    s.send("vgicstat\n")
    s.expect("hypervisor> ", 30.0, start=p)
    stats = re.search(vm1.re, s.buf[p:])
    assert stats, s.buf[p:]
    pending, dropped = map(int, stats.group(4, 5))
    assert pending == 0 and seen == min(72, nr_lrs + 64) and seen + dropped == 72, (
        seen, pending, dropped, nr_lrs)
