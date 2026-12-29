# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Dual-VM (VM0 RTOS + VM1 bare-metal) scheduling, virtio, fault & Stage-2 ACL gates."""

from __future__ import annotations

import os
import re

from .. import recipes, serial
from ..registry import gate


def _attach(ctx, vm_id: int, prompt: str, *, pre_sleep: float = 0.0):
    recipes.attach_vm(ctx.s, vm_id, prompt, pre_sleep_s=pre_sleep,
                      wake_retries=6, timeout_s=25.0)


def _release_host(ctx) -> None:
    p = ctx.mark()
    ctx.s.send("host\n")
    ctx.s.expect("console -> host", 30.0, start=p)


def _escape(ctx) -> None:
    p = ctx.mark()
    ctx.s.send(b"\x1d")
    ctx.s.expect("console -> host (escape)", 30.0, start=p)


@gate("20.dual.basic", "dual-VM running, vmdbg/vmstat quanta accounting, vm0/vm1 echo",
      fixture="dual", isolated=True)
def gate_dual_basic(ctx):
    s = ctx.s
    if b"dbg: mdscr probe 0x0000000000000000" not in s.buf:
        raise AssertionError("vm1 mdscr probe missing from boot stream: %r"
                             % s.buf[-400:])

    p = ctx.mark()
    s.send("vmdbg\n")
    s.expect("vm0.v0: mdscr=0x", 60.0, start=p)

    _attach(ctx, 1, "\nvm1> ")
    p = ctx.mark()
    s.send("help\n")
    s.expect("Commands: echo <text>", 30.0, start=p)
    s.expect("Console: Ctrl-^", 30.0, start=p)
    s.expect("vm1> ", 30.0, start=p)
    for command in (b"vgicprio", b"vgicyield", b"vgicdrop", b"a32sync", b"a32irq"):
        assert command + b"  " in s.buf[p:], command
    p = ctx.mark()
    # Pace input by echo, isolating the line limit from the RX FIFO limit.
    for chunk in ["echo "] + ["X" * 16] * 7 + ["X" * 10]:
        start = ctx.mark()
        s.send(chunk)
        s.expect(chunk, 30.0, start=start)
    s.send("X\n")
    s.expect("input overflow, retype line", 30.0, start=p)
    s.expect("vm1> ", 30.0, start=p)
    assert b"\n" + b"X" * 122 not in s.buf[p:]
    serial.token_echo(s, "GOKB%d" % os.getpid())
    _release_host(ctx)

    p = ctx.mark()
    s.send("vmstat\n")
    s.expect("[0] VM_RUNNING", 30.0, start=p)
    s.expect("[1] VM_RUNNING", 30.0, start=p)
    s.expect("preempts: ", 30.0, start=p)
    s.expect("vm-preempts: vm0=", 30.0, start=p)
    s.expect("quanta: vm0=", 30.0, start=p)
    if not re.search(rb"preempts: (\d+)", s.buf[p:]):
        raise AssertionError("vmstat preempts line missing: %r"
                             % s.buf[p:][-120:])

    _attach(ctx, 0, "\r\nash> ", pre_sleep=0.0)
    p2 = ctx.mark()
    serial.token_echo(s, "GOKA%d" % os.getpid())
    if re.search(rb"rtos: alive", s.buf[p2:]):
        raise AssertionError("spontaneous heartbeat at interactive prompt: %r"
                             % s.buf[p2:][-200:])
    _escape(ctx)

    _attach(ctx, 1, "\nvm1> ")
    p = ctx.mark()
    s.send("el1fault\n")
    s.expect("guest exception vector=4 ESR=", 30.0, start=p)
    s.expect(" SPSR=", 30.0, start=p)
    s.expect("\n", 30.0, start=s.buf.index(b" SPSR=", p))
    assert re.search(rb"vector=4 ESR=[0-9a-f]{16} ELR=[0-9a-f]{16} "
                     rb"FAR=[0-9a-f]{16} SPSR=[0-9a-f]{16}", s.buf[p:]), s.buf[p:]


@gate("21.dual.sleep_fairness", "dual sleep: vm1 WAIT fairness, rtos 2s beats vm1 4s, both alive",
      fixture="dual", isolated=True, weight=4)
def gate_dual_sleep_fairness(ctx):
    s = ctx.s
    _attach(ctx, 1, "\nvm1> ")
    p_sleep4 = ctx.mark()
    s.send("sleep 4\n")
    s.expect("sleeping...", 30.0, start=p_sleep4)
    _escape(ctx)

    serial.token_echo(s, "FAIR%d" % os.getpid())

    _attach(ctx, 0, "\r\nash> ", pre_sleep=0.0)
    p = ctx.mark()
    s.send("rtctl sleep 2\n")
    s.expect("sleeping...", 30.0, start=p)
    _escape(ctx)

    s.expect("[vm0] slept (rtos sleep)", 45.0, start=p)
    p_ord = s.buf.index(b"[vm0] slept (rtos sleep)") + 1
    s.expect("[vm1] slept (vtimer irq)", 45.0, start=p_ord)

    _attach(ctx, 0, "\r\nash> ", pre_sleep=0.0)
    serial.token_echo(s, "DUAL%d" % os.getpid())
    _escape(ctx)


@gate("22.dual.virtio_persist", "virtio-blk R/W IRQ, vmkill deny after exit, data persists across recreate",
      fixture="dual", isolated=True, timeout_s=180.0)
def gate_dual_virtio_persist(ctx):
    s = ctx.s
    _attach(ctx, 1, "\nvm1> ")
    p = ctx.mark()
    s.send("dwrite\n")
    s.expect("blk wrote", 45.0, start=p)
    p = ctx.mark()
    s.send("dread\n")
    s.expect("blk read: ESHINE-BLK-persist", 45.0, start=p)

    p = ctx.mark()
    s.send("exit\n")
    s.expect("vm1: VM_DEAD", 45.0, start=p)
    p = ctx.mark()
    s.send("vmkill 1\n")
    s.expect("kill denied", 30.0, start=p)

    p = ctx.mark()
    s.send("vmcreate 1\n")
    s.expect("vm1: CREATED", 30.0, start=p)
    s.send("vmrun 1\n")
    s.expect("[vm1] eshine-guest VM1 @EL1", 60.0, start=p)
    _attach(ctx, 1, "\nvm1> ")
    p = ctx.mark()
    s.send("dread\n")
    s.expect("blk read: ESHINE-BLK-persist", 45.0, start=p)


@gate("23.dual.fault_isolation", "vm1 fault -> VM_DEAD isolated, vmstat overview and detail, host tick/echo alive",
      fixture="dual", isolated=True)
def gate_dual_fault_isolation(ctx):
    s = ctx.s
    _attach(ctx, 1, "\nvm1> ")
    p = ctx.mark()
    s.send("fault\n")
    s.expect("fault: ESR=0x", 30.0, start=p)
    s.expect("vm1: faulted -> VM_DEAD", 30.0, start=p)

    p = ctx.mark()
    s.send("vmstat\n")
    s.expect("[0] VM_RUNNING", 30.0, start=p)
    s.expect("[1] VM_DEAD", 30.0, start=p)
    s.expect("hypervisor> ", 30.0, start=p)

    p = ctx.mark()
    s.send("vmstat 1\n")
    s.expect("vm1: state=VM_DEAD", 30.0, start=p)

    serial.token_echo(s, "ESHINEOK%d" % (os.getpid() + 1))
    serial.tick_pair(s, "post-guest tick")


@gate("24.dual.stage2_acl", "stage-2 SH/AF, xvm safeshm round-trip, ACL revoke fault & durable re-grant",
      fixture="dual", isolated=True, timeout_s=240.0)
def gate_dual_stage2_acl(ctx):
    s = ctx.s

    p = ctx.mark()
    s.send("vms2 1\n")
    s.expect("vm1: s2 ram l2=0x", 30.0, start=p)
    s.expect("hypervisor> ", 30.0, start=p)
    match = re.search(rb"vm1: s2 ram l2=0x([0-9a-f]{16})\r?\n", s.buf[p:])
    assert match, "missing VM1 L2 RAM descriptor"
    desc = int(match[1], 16)
    assert desc & 0x3 == 0x1, "expected valid L2 block: %#x" % desc
    assert (desc >> 8) & 0x3 == 0x3, "RAM must be Inner Shareable: %#x" % desc
    assert (desc >> 10) & 0x1 == 0x1, "RAM access flag must be set: %#x" % desc

    _attach(ctx, 1, "\nvm1> ")
    p = ctx.mark()
    s.send("xvm\n")
    s.expect("xvm: waiting for vm0", 45.0, start=p)
    s.expect("xvm: got 'ping from vm0'", 45.0, start=p)
    s.expect("xvm: acked", 30.0, start=p)
    s.expect("vm1> ", 30.0, start=p)
    _release_host(ctx)
    recipes.wake_host(s, timeout_s=25.0)

    p = ctx.mark()
    s.send("xvmacl 1 off\n")
    s.expect("xvm: window revoked", 30.0, start=p)
    _attach(ctx, 1, "\nvm1> ")
    p = ctx.mark()
    s.send("xvm\n")
    s.expect("vm1: faulted -> VM_DEAD", 30.0, start=p)
    fault = s.buf[p:]
    match = re.search(rb"fault: ESR=0x([0-9a-f]+) FAR=0x([0-9a-f]+) "
                      rb"HPFAR=0x([0-9a-f]+)", fault)
    assert match, "missing guest abort syndrome"
    esr, far, hpfar = (int(value, 16) for value in match.groups())
    assert esr >> 26 == 0x24 and esr & 0x3f == 0x06, (
        "expected lower-EL data abort with L2 translation fault: ESR=%#x" % esr)
    assert far & ~0xfff == 0x41200000 and hpfar << 8 == 0x41200000, (
        "expected safeshm access fault: FAR=%#x HPFAR=%#x" % (far, hpfar))
    assert b"xvm: got" not in fault and b"xvm: acked" not in fault, (
        "guest accessed safeshm after revocation")
    recipes.wake_host(s, timeout_s=25.0)
    p = ctx.mark()
    s.send("vmstat\n")
    s.expect("VM_DEAD", 30.0, start=p)

    p = ctx.mark()
    s.send("xvmacl 1 on\n")
    s.expect("xvm: window granted", 30.0, start=p)
    p = ctx.mark()
    s.send("vmcreate 1\n")
    s.expect("vm1: CREATED", 30.0, start=p)
    p = ctx.mark()
    s.send("vmrun 1\n")
    s.expect("dbg: mdscr probe 0x0000000000000000", 60.0, start=p)

    p = ctx.mark()
    s.send("vmkill 1\n")
    s.expect("killed", 30.0, start=p)
    p = ctx.mark()
    s.send("xvmacl 1 off\n")
    s.expect("xvm: window revoked", 30.0, start=p)
    p = ctx.mark()
    s.send("xvmacl 1 on\n")
    s.expect("xvm: window granted", 30.0, start=p)
