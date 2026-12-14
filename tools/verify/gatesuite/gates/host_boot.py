# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Host boot and host-shell gates 1..8 (fresh host fixture each)."""

from __future__ import annotations

import os
import re

from .. import artifacts, serial
from ..registry import gate


@gate(1, "banner ok", fixture="host", suites=("smoke", "green"))
def gate_1(ctx):
    if artifacts.BANNER not in ctx.s.buf:
        raise AssertionError("banner missing: %r" % ctx.s.tail(400))


@gate(2, "shell prompt ok", fixture="host", suites=("smoke", "green"))
def gate_2(ctx):
    s = ctx.s
    s.expect("Commands: help (list)  vmls (VMs)  version (build)\r\nhypervisor> ",
             30.0)

    p = ctx.mark()
    s.send("help\n")
    s.expect("Hypervisor commands\r\n", 30.0, start=p)
    start = s.buf.index(b"Hypervisor commands\r\n", p)
    s.expect("hypervisor> ", 30.0, start=start)
    end = s.buf.index(b"hypervisor> ", start)
    overview = s.buf[start:end].splitlines()
    assert len(overview) <= 10, "help overview exceeds ten lines"
    for heading in (b"VM:", b"Inspect:", b"Logs:", b"System:"):
        assert any(line.lstrip().startswith(heading) for line in overview), heading
    for entry in (b"vms2", b"xvmacl", b"help <command>"):
        assert entry in s.buf[start:end], entry

    p = ctx.mark()
    s.send("help vmconsole  \n")
    s.expect("Usage: vmconsole <id|host>", 30.0, start=p)
    s.expect("Ctrl-] returns to the hypervisor from a guest.", 30.0, start=p)
    s.expect("hypervisor> ", 30.0, start=p)

    p = ctx.mark()
    s.send("help nonexistent\n")
    s.expect("No help for that command.", 30.0, start=p)
    s.expect("hypervisor> ", 30.0, start=p)


@gate(3, "cpu1/2/3 online (psci cpu_on) — three secondary cores up",
      fixture="host", suites=("smoke", "green"))
def gate_3(ctx):
    for core in (b"cpu1", b"cpu2", b"cpu3"):
        ctx.s.expect(core + b": online (psci cpu_on)", 10.0)


@gate(4, "host token double-echo ok", fixture="host",
      suites=("smoke", "green"))
def gate_4(ctx):
    serial.token_echo(ctx.s, "ESHINEOK%d" % os.getpid())


@gate(5, "tick grows (CNTHP->GICv3->EL2 IRQ)", fixture="host",
      suites=("smoke", "green"))
def gate_5(ctx):
    serial.tick_pair(ctx.s, "host tick")


@gate(6, "vmls: empty table", fixture="host", suites=("smoke", "green"))
def gate_6(ctx):
    for typed in ("vmls", "  vmls\t", "\x7fvmls", "\u3000vmls\xa0",
                  "\x1b[200~vmls\x1b[201~"):
        p = ctx.mark()
        ctx.s.send(typed + "\n")
        ctx.s.expect("hypervisor> ", 30.0, start=p)
        out = ctx.s.buf[p:]
        assert b"VM table:" in out, (typed, out)
        for slot in range(3):
            assert ("[%d] VM_INIT" % slot).encode() in out

    for arg in ("0", "1", "5"):
        p = ctx.mark()
        ctx.s.send("vmls " + arg + "\n")
        ctx.s.expect("hypervisor> ", 30.0, start=p)
        out = ctx.s.buf[p:]
        assert b"Usage: vmls" in out and b"VM table:" not in out



@gate(7, "vmcreate 0 -> CREATED", fixture="host",
      suites=("smoke", "green"))
def gate_7(ctx):
    p = ctx.mark()
    ctx.s.send("vmcreate 0\n")
    ctx.s.expect("vm0: CREATED", 30.0, start=p)


@gate(8, "vmconsole state gate: denied before vmrun", fixture="host",
      suites=("smoke", "green"))
def gate_8(ctx):
    p = ctx.mark()
    ctx.s.send("vmcreate 0\n")
    ctx.s.expect("vm0: CREATED", 30.0, start=p)
    p = ctx.mark()
    ctx.s.send("vmconsole 0\n")
    ctx.s.expect("vm0: denied: not running", 30.0, start=p)


@gate(185, "el2 stage-1 mmu: SCTLR M/C/I/A=0, W^X L3 split, UART Device+XN, 4-core up",
      fixture="host", suites=("smoke", "green"))
def gate_185(ctx):
    for core in (b"cpu1", b"cpu2", b"cpu3"):
        ctx.s.expect(core + b": online (psci cpu_on)", 10.0)

    p = ctx.mark()
    ctx.s.send("el2mmu\n")
    ctx.s.expect("uart   va=0x", 30.0, start=p)
    ctx.s.expect("hypervisor> ", 30.0, start=p)
    out = ctx.s.buf[p:]

    hdr = re.search(
        rb"el2mmu: sctlr=0x([0-9a-f]{16}) tcr=0x([0-9a-f]{16}) "
        rb"mair=0x([0-9a-f]{16}) ttbr0=0x([0-9a-f]{16}) cpus=0x([0-9a-f]{16})",
        out,
    )
    assert hdr, "missing el2mmu header: %r" % out[-400:]
    sctlr, tcr, mair, ttbr0, cpus = (int(x, 16) for x in hdr.groups())

    assert (sctlr & (1 << 0)) == (1 << 0), "SCTLR_EL2.M must be 1: %#x" % sctlr
    assert (sctlr & (1 << 1)) == 0, "SCTLR_EL2.A must be 0: %#x" % sctlr
    assert (sctlr & (1 << 2)) == (1 << 2), "SCTLR_EL2.C must be 1: %#x" % sctlr
    assert (sctlr & (1 << 12)) == (1 << 12), "SCTLR_EL2.I must be 1: %#x" % sctlr

    assert (mair & 0xFF) == 0xFF, "MAIR Attr0 must be 0xFF (Normal WBWA): %#x" % mair
    assert ((mair >> 8) & 0xFF) == 0x00, "MAIR Attr1 must be 0x00 (Device-nGnRnE): %#x" % mair

    assert (tcr & 0x3F) == 25, "TCR T0SZ must be 25: %#x" % tcr
    assert ((tcr >> 8) & 0x3) == 1, "TCR IRGN0 must be WBWA(1): %#x" % tcr
    assert ((tcr >> 10) & 0x3) == 1, "TCR ORGN0 must be WBWA(1): %#x" % tcr
    assert ((tcr >> 12) & 0x3) == 3, "TCR SH0 must be IS(3): %#x" % tcr
    assert ((tcr >> 14) & 0x3) == 0, "TCR TG0 must be 4KB(0): %#x" % tcr
    assert ((tcr >> 16) & 0x7) == 2, "TCR PS must be 40bit(2): %#x" % tcr

    assert ttbr0 != 0 and (ttbr0 & 0xFFF) == 0, "TTBR0_EL2 invalid: %#x" % ttbr0
    assert (cpus & 0xF) == 0xF, "all 4 CPUs must enable EL2 MMU: cpus=%#x" % cpus

    def _parse_entry(name: bytes):
        m = re.search(
            rb"\b" + name + rb"\s+va=0x([0-9a-f]{16}) desc=0x([0-9a-f]{16})",
            out,
        )
        assert m, "missing %s descriptor line: %r" % (name.decode(), out[-400:])
        return int(m[1], 16), int(m[2], 16)

    text_va, text_desc = _parse_entry(b"text")
    rodata_va, rodata_desc = _parse_entry(b"rodata")
    data_va, data_desc = _parse_entry(b"data")
    uart_va, uart_desc = _parse_entry(b"uart")

    for name, va, desc in (("text", text_va, text_desc),
                           ("rodata", rodata_va, rodata_desc),
                           ("data", data_va, data_desc)):
        assert (va & 0xFFF) == 0, "%s va not 4KB-aligned: %#x" % (name, va)
        assert (desc & 0x3) == 0x3, "%s must be L3 page desc: %#x" % (name, desc)
        assert ((desc >> 10) & 0x1) == 1, "%s AF must be 1: %#x" % (name, desc)
        assert ((desc >> 8) & 0x3) == 3, "%s SH must be IS(3): %#x" % (name, desc)
        assert ((desc >> 2) & 0x7) == 0, "%s AttrIndx must be 0 (Normal): %#x" % (name, desc)

    assert ((text_desc >> 6) & 0x3) == 2, "text AP must be RO: %#x" % text_desc
    assert ((text_desc >> 54) & 0x1) == 0, "text XN must be 0: %#x" % text_desc

    assert rodata_va > text_va, "rodata_va (%#x) <= text_va (%#x)" % (rodata_va, text_va)
    assert ((rodata_desc >> 6) & 0x3) == 2, "rodata AP must be RO: %#x" % rodata_desc
    assert ((rodata_desc >> 54) & 0x1) == 1, "rodata XN must be 1: %#x" % rodata_desc

    assert data_va > rodata_va, "data_va (%#x) <= rodata_va (%#x)" % (data_va, rodata_va)
    assert ((data_desc >> 6) & 0x3) == 0, "data AP must be RW: %#x" % data_desc
    assert ((data_desc >> 54) & 0x1) == 1, "data XN must be 1: %#x" % data_desc

    assert uart_va == 0x09000000, "uart va mismatch: %#x" % uart_va
    assert (uart_desc & 0x3) in (1, 3), "uart desc invalid: %#x" % uart_desc
    assert ((uart_desc >> 10) & 0x1) == 1, "uart AF must be 1: %#x" % uart_desc
    assert ((uart_desc >> 2) & 0x7) == 1, "uart AttrIndx must be 1 (Device): %#x" % uart_desc
    assert ((uart_desc >> 6) & 0x3) == 0, "uart AP must be RW: %#x" % uart_desc
    assert ((uart_desc >> 54) & 0x1) == 1, "uart XN must be 1: %#x" % uart_desc
