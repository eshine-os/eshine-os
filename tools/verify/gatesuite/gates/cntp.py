# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Guest CNTP_*_EL0 virtualization, hardware non-leakage, and CNTV isolation."""

from __future__ import annotations

import re

from .. import recipes, serial
from ..registry import gate


@gate("62.host.cntp_access",
      "CNTP_*_EL0 per-vCPU virtualization, no physical timer leak, and CNTV isolation",
      fixture="host", artifacts=("elf",), isolated=True, timeout_s=180.0)
def gate_cntp_access(ctx):
    s = ctx.s
    recipes.vm0_ready(s, ctx.env, attach=False)
    recipes.vm1_ready(s, ctx.env)

    p = ctx.mark()
    s.send("cntptest\n")
    s.expect("\nvm1> ", 60.0, start=p)
    lines = s.buf[p:].splitlines()
    for case in ("ctl", "cval", "tval", "cntv-iso"):
        if lines.count(f"cntp {case} OK".encode()) != 1:
            raise AssertionError(f"CNTP {case} failed: {s.buf[p:][-400:]!r}")
    serial.token_echo(s, "CNTP1")

    recipes.escape_to_host(s)
    p = ctx.mark()
    s.send("cntpstat\n")
    s.expect("hypervisor> ", 30.0, start=p)
    out = s.buf[p:]

    hdr = re.search(
        rb"cntp: hw_cnthctl=0x([0-9a-f]{16}) hw_cntp_ctl=0x([0-9a-f]{16})",
        out,
    )
    assert hdr, f"missing cntpstat header: {out[-400:]!r}"
    hw_cnthctl = int(hdr.group(1), 16)
    hw_cntp_ctl = int(hdr.group(2), 16)
    assert (hw_cnthctl & 0x3) == 0x1, (
        f"CNTHCTL_EL2 must set EL1PCTEN=1 and EL1PCEN=0: {hw_cnthctl:#x}")
    assert hw_cntp_ctl == 0, (
        f"physical CNTP_CTL_EL0 leaked guest state: {hw_cntp_ctl:#x}")

    vm1 = re.search(
        rb"vm1\.v0: ctl=0x([0-9a-f]{16}) cval=0x([0-9a-f]{16}) traps=(\d+)",
        out,
    )
    assert vm1, f"missing vm1.v0 cntpstat line: {out[-400:]!r}"
    assert int(vm1.group(1), 16) == 0x3, f"vm1.v0 ctl mismatch: {vm1.group(1)!r}"
    assert int(vm1.group(2), 16) == 0x00abcdef12345678, (
        f"vm1.v0 cval mismatch: {vm1.group(2)!r}")
    assert int(vm1.group(3)) >= 15, (
        f"vm1.v0 expected trapped CNTP accesses: traps={vm1.group(3)!r}")

    for vidx in (0, 1):
        vm0 = re.search(
            rb"vm0\.v" + str(vidx).encode() +
            rb": ctl=0x([0-9a-f]{16}) cval=0x([0-9a-f]{16}) traps=(\d+)",
            out,
        )
        assert vm0, f"missing vm0.v{vidx} cntpstat line: {out[-400:]!r}"
        assert int(vm0.group(1), 16) == 0 and int(vm0.group(2), 16) == 0, (
            f"vm0.v{vidx} leaked CNTP state: {vm0.groups()!r}")
        assert int(vm0.group(3)) == 0, (
            f"vm0.v{vidx} unexpected CNTP traps during boot: {vm0.group(3)!r}")

    recipes.attach_vm(s, 0, "\r\nrtos> ", wake_retries=6, timeout_s=60.0)
    serial.token_echo(s, "CNTP0")
