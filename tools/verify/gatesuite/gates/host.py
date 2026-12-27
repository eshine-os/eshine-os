# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Host EL2 and hypervisor-shell gates."""

from __future__ import annotations

import os
import re

from .. import artifacts, serial
from ..registry import gate


def _line(s, text: str) -> int:
    data = text if text.endswith("\n") else text + "\n"
    p = len(s.buf)
    if len(data) > 16:
        s.send_guest(data)
    else:
        s.send(data)
    return p


@gate("01.host.boot", "banner, shell prompt, help/keys, line editing, Ctrl-C dump interrupt, echo, tick, and vmstat",
      fixture="host", suites=("smoke", "green"))
def gate_host_boot(ctx):
    s = ctx.s
    if artifacts.BANNER not in s.buf:
        raise AssertionError("banner missing: %r" % s.tail(400))

    s.expect("Commands: help (list)  vmstat (VMs)  version (build)\r\nhypervisor> ",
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
    for entry in (b"vms2", b"xvmacl", b"vmstat", b"vwdg", b"rebootlog",
                  b"help <command>", b"help keys", b"Console: Ctrl-^"):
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

    p = ctx.mark()
    s.send("help keys\n")
    s.expect("Ctrl+C", 30.0, start=p)
    s.expect("Interruptible dumps: vmtrail, gdump, logdump.", 30.0, start=p)
    s.expect("hypervisor> ", 30.0, start=p)

    p = ctx.mark()
    s.send("help ke\t\n")
    s.expect("Interruptible dumps: vmtrail, gdump, logdump.", 30.0, start=p)
    s.expect("hypervisor> ", 30.0, start=p)

    p = ctx.mark()
    s.send_guest("echo bad world\x01" + "\x1b[C" * 5 + "\x1b[3~" * 4
                 + "good \x05 drop\x17\x7f\n")
    s.expect("\ngood world\r\n", 30.0, start=p)
    s.expect("hypervisor> ", 30.0, start=p)

    p = ctx.mark()
    s.send_guest("junk\x15echo keep-tail\x1b[D\x1b[D\x1b[D\x1b[D\x1b[D\x0b\x0c\n")
    s.expect("\x1b[2J\x1b[H", 30.0, start=p)
    cls_end = s.buf.index(b"\x1b[2J\x1b[H", p) + len(b"\x1b[2J\x1b[H")
    s.expect("\nkeep\r\n", 30.0, start=cls_end)
    s.expect("hypervisor> ", 30.0, start=cls_end)
    assert b"tail" not in s.buf[cls_end:], s.buf[cls_end:]

    for line, want in (("echo hist-a\n", "\nhist-a\r\n"),
                       ("echo hist-b\n", "\nhist-b\r\n")):
        p = ctx.mark()
        s.send(line)
        s.expect(want, 30.0, start=p)
        s.expect("hypervisor> ", 30.0, start=p)
    p = ctx.mark()
    s.send("echo nope\x03")
    s.expect("^C", 30.0, start=p)
    s.expect("hypervisor> ", 30.0, start=p)
    p = ctx.mark()
    s.send("\x1b[A\n")
    s.expect("\nhist-b\r\n", 30.0, start=p)
    s.expect("hypervisor> ", 30.0, start=p)
    p = ctx.mark()
    s.send_guest("echo draft-ok\x1b[A\x1b[B\n")
    s.expect("\ndraft-ok\r\n", 30.0, start=p)
    s.expect("hypervisor> ", 30.0, start=p)

    p = ctx.mark()
    s.send_guest("a" * 70 + "\n")
    s.expect("line too long, discarded", 30.0, start=p)
    s.expect("hypervisor> ", 30.0, start=p)

    # A boot-only ring can finish before the UART delivers Ctrl-C.
    # Seed several KiB and interrupt only once the dump is in progress.
    for _ in range(16):
        p = _line(s, "logdemo")
        s.expect("suppressed=7\r\nhypervisor> ", 30.0, start=p, drain=False)

    p = _line(s, "logdump")
    s.expect("logdump: --- ring start ---", 30.0, start=p, drain=False)
    s.expect("logdemo err line 1", 30.0, start=p, drain=False)
    interrupt = ctx.mark()
    s.send("\x03")
    s.expect("^C\r\nhypervisor> ", 30.0, start=interrupt)
    assert b"logdump: --- ring end ---" not in s.buf[p:], s.buf[p:]
    p = ctx.mark()
    s.send("echo int-alive\n")
    s.expect("\nint-alive\r\n", 30.0, start=p)
    s.expect("hypervisor> ", 30.0, start=p)

    serial.token_echo(s, "ESHINEOK%d" % os.getpid())
    serial.tick_pair(s, "host tick")

    for typed in ("vmstat", "  vmstat\t", "\x7fvmstat", "\u3000vmstat\xa0",
                  "\x1b[200~vmstat\x1b[201~"):
        p = ctx.mark()
        s.send(typed + "\n")
        s.expect("hypervisor> ", 30.0, start=p)
        out = s.buf[p:]
        assert b"VM table:" in out, (typed, out)
        for slot in range(3):
            assert ("[%d] VM_INIT" % slot).encode() in out

    for slot in range(3):
        p = ctx.mark()
        s.send("vmstat %d\n" % slot)
        s.expect("hypervisor> ", 30.0, start=p)
        out = s.buf[p:]
        assert ("vm%d: state=VM_INIT generation=0x" % slot).encode() in out, out
        assert b"budget_cycles=0x" in out and b"VM table:" not in out, out

    for arg in ("3", "5", "-1", "0x", "1 2"):
        p = ctx.mark()
        s.send("vmstat " + arg + "\n")
        s.expect("hypervisor> ", 30.0, start=p)
        out = s.buf[p:]
        assert b"Usage: vmstat [id]" in out, out
        assert b"VM table:" not in out and b"generation=0x" not in out, out

    for old in ("vmls", "vminfo", "state", "logmods", "vwdgstat"):
        assert old.encode() not in s.buf[start:end]
        p = ctx.mark()
        s.send(old + "\n")
        s.expect("unknown command: " + old + " (try help)", 30.0, start=p)
        s.expect("hypervisor> ", 30.0, start=p)

    p = ctx.mark()
    s.send("vdev stat\n")
    s.expect("Usage: vdev [test|lat|con <vm> <port> <msg>]", 30.0, start=p)
    s.expect("hypervisor> ", 30.0, start=p)


@gate("02.host.mmu", "PSCI online + EL2 Stage-1 MMU W^X L3 split, pool & UART Device+XN",
      fixture="host", suites=("smoke", "green"))
def gate_host_mmu(ctx):
    expected_cpus = {"4c": 4, "8c": 8, "12c8g": 12}[ctx.env.profile]
    for i in range(1, expected_cpus):
        ctx.s.expect(f"cpu{i}: online (psci cpu_on)".encode(), 10.0)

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
    expected_mask = (1 << expected_cpus) - 1
    assert (cpus & expected_mask) == expected_mask, (
        "all %d CPUs must enable EL2 MMU: cpus=%#x" % (expected_cpus, cpus))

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

    pool = re.search(rb"\bpool\s+used=(\d+)/(\d+) pa_bits=(\d+)", out)
    assert pool, "missing el2mmu pool line: %r" % out[-400:]
    pool_used, pool_total, pa_bits = (int(x) for x in pool.groups())
    assert 0 < pool_used <= pool_total, (
        "invalid el2mmu pool usage: %d/%d" % (pool_used, pool_total))
    assert pa_bits >= 32, "invalid pa_bits: %d" % pa_bits

    p_b = ctx.mark()
    ctx.s.send("board\n")
    ctx.s.expect("board: QEMU virt (qemu_virt)", 30.0, start=p_b)
    ctx.s.expect("drv=pl011", 30.0, start=p_b)
    ctx.s.expect("hypervisor> ", 30.0, start=p_b)


@gate("03.host.log", "host logdemo filter/ratelimit, loglevel settings and registry, and logdump ring",
      fixture="host", isolated=True)
def gate_host_log(ctx):
    s = ctx.s
    p1 = _line(s, "logdemo")
    s.expect("logdemo err line 1", 60.0, start=p1)
    s.expect("logdemo wrn line 2", 60.0, start=p1)
    s.expect("logdemo inf line 3", 60.0, start=p1)
    s.expect("ratelimit pass=3 suppressed=7", 60.0, start=p1)
    if b"logdemo dbg line" in s.buf[p1:]:
        raise AssertionError("logdemo: dbg visible at default INF: %r"
                             % s.buf[p1:][-300:])

    p2 = _line(s, "loglevel elog dbg")
    s.expect("loglevel: elog dbg", 60.0, start=p2)
    p_demo = _line(s, "logdemo")
    trailer = b"ratelimit pass=3 suppressed=7"
    s.expect(trailer, 60.0, start=p_demo)
    output = s.buf[p_demo:s.buf.index(trailer, p_demo)]
    if b"logdemo dbg line 4" not in output:
        raise AssertionError("logdemo: dbg missing at DBG: %r" % output[-300:])
    if b"logdemo trc line 5" in output:
        raise AssertionError("logdemo: trc visible at DBG: %r" % output[-300:])

    p3 = _line(s, "loglevel")
    s.expect("elog: dbg", 60.0, start=p3)
    s.expect("boot: inf", 60.0, start=p3)

    p4 = _line(s, "logdump")
    s.expect("logdump: --- ring start ---", 60.0, start=p4)
    s.expect("log core up, mods=2", 60.0, start=p4)
    s.expect("logdump: --- ring end ---", 60.0, start=p4)


@gate("04.host.vmtrail", "host vmtrail cpu3/cpu0 filtered queries without cross-CPU leaks",
      fixture="host")
def gate_host_vmtrail(ctx):
    s = ctx.s
    p3 = _line(s, "vmtrail 16 cpu3")
    s.expect("cpu3", 60.0, start=p3)
    if b"cpu0" in s.buf[p3:]:
        raise AssertionError("vmtrail cpu3 filter leaks cpu0 lines")

    p0 = _line(s, "vmtrail 16 cpu0")
    s.expect("cpu0", 60.0, start=p0)
    if b"cpu3" in s.buf[p0:]:
        raise AssertionError("vmtrail cpu0 filter leaks cpu3 lines")


@gate("05.host.vm_lifecycle_gate", "vmcreate 0 -> CREATED and vmconsole denied before vmrun",
      fixture="host", suites=("smoke", "green"), isolated=True)
def gate_host_vm_lifecycle_gate(ctx):
    s = ctx.s
    p = ctx.mark()
    s.send("vmcreate 0\n")
    s.expect("vm0: CREATED", 30.0, start=p)
    p = ctx.mark()
    s.send("vmconsole 0\n")
    s.expect("vm0: denied: not running", 30.0, start=p)
