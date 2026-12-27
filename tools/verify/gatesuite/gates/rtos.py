# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""VM0 RTOS boot and core kernel gates."""

from __future__ import annotations

import re
import socket
import time

from .. import recipes
from ..registry import gate


@gate("06.rtos.boot", "vm0 boot stream (fdt/pl011/gicv3/virtio/rtos up) + RX wake attach/escape",
      fixture="vm0boot", artifacts=("elf", "busybox"), suites=("smoke", "green"), isolated=True)
def gate_rtos_boot(ctx):
    s = ctx.s
    p = ctx.mark()
    s.send("vmcreate 0\n")
    s.expect("vm0: CREATED", 30.0, start=p)
    p = ctx.mark()
    s.send("vmrun 0\n")
    for anchor in (
        b"[vm0] eshine-rtos",
        b"[vm0] fdt ok: cpu arm,cortex-a57",
        b"[vm0] fdt ok: uart arm,pl011",
        b"[vm0] fdt ok: blk virtio,mmio",
        b"[vm0] pl011 on: amba 00141011",
        b"[vm0] gicd v3 ok",
        b"[vm0] gic on: 27 33 35",
        b"[vm0] uart irq on",
        b"[vm0] virtio blk on",
        b"[vm0] rtos: up (eshine-rtos",
        b"srv: pm bound stdio",
        b"init: inittab processed",
    ):
        s.expect(anchor, 90.0, start=p)

    recipes.wait_quiet(s)
    p_att = ctx.mark()
    recipes.attach_vm(s, 0, "\r\nash> ", pre_sleep_s=0.0,
                      wake_retries=6, timeout_s=25.0)
    assert b"hypervisor> " not in s.buf[p_att:], "host prompt printed on guest attach"
    p_esc = ctx.mark()
    s.send(b"\x1d")
    s.expect("console -> host (escape)\r\nhypervisor> ", 30.0, start=p_esc)


@gate("07.rtos.core_tasks", "selftest, ps, spawn, sleep, help/demos, line editing, and Ctrl-C sleep interrupt",
      fixture="vm0", weight=4)
def gate_rtos_core_tasks(ctx):
    s = ctx.s
    p = recipes.shell_line(ctx.s, "rttest selftest")
    s.expect("selftest OK", 60.0, start=p)
    s.expect("ash> ", 30.0, start=p)

    p = recipes.shell_line(ctx.s, "rtctl ps")
    s.expect("ps: task table", 30.0, start=p)
    s.expect("ash> ", 30.0, start=p)
    for row in (b"shell", b"heartbeat", b"idle", b"blk msg"):
        if row not in s.buf[p:]:
            raise AssertionError("ps missing row %r: %r" % (row, s.buf[p:][-300:]))

    p = recipes.shell_line(ctx.s, "rtctl spawn gate16")
    s.expect("gate16: hello from task", 45.0, start=p)
    s.expect("ash> ", 30.0, start=p)

    p = recipes.shell_line(ctx.s, "rtctl sleep 3")
    s.expect("sleeping...", 30.0, start=p)
    s.expect("slept (rtos sleep)", 60.0, start=p)
    end = s.buf.index(b"slept (rtos sleep)", p)
    if b"rtos: alive" not in s.buf[p:end]:
        raise AssertionError("no heartbeat during shell sleep: %r"
                             % s.buf[p:end][-200:])

    p = recipes.shell_line(ctx.s, "rttest list")
    s.expect("demo <name>", 30.0, start=p)
    s.expect("Process", 30.0, start=p)
    s.expect("System", 30.0, start=p)
    s.expect("ash> ", 30.0, start=p)

    p = recipes.shell_line(s, "rttest demo uname", approve=True)
    s.expect("uname: eshine-os 27.04 aarch64 ok", 30.0, start=p)
    s.expect("ash> ", 30.0, start=p)

    # Exercise the built-in editor only after an explicit recovery request.
    p = recipes.shell_line(s, "rtctl rescue", approve=True)
    s.expect("rescue> ", 30.0, start=p)
    p = recipes.shell_line(ctx.s, "help")
    s.expect("Rescue commands", 30.0, start=p)
    s.expect("Recovery:  help  echo  ps", 30.0, start=p)
    s.expect("Keys     Up/Down", 30.0, start=p)
    s.expect("Console  Ctrl-]", 30.0, start=p)
    s.expect("rescue> ", 30.0, start=p)

    p = recipes.shell_line(ctx.s, "help keys")
    s.expect("Ctrl+C", 30.0, start=p)
    s.expect("rescue> ", 30.0, start=p)

    p = recipes.shell_line(ctx.s, "help bogus")
    s.expect("unknown help topic (try help)", 30.0, start=p)
    s.expect("rescue> ", 30.0, start=p)

    p = ctx.mark()
    s.send("hea\t\n")
    s.expect("health: uptime ", 30.0, start=p)
    s.expect("rescue> ", 30.0, start=p)

    p = ctx.mark()
    s.send("help ke\t\n")
    s.expect("Ctrl+C", 30.0, start=p)
    s.expect("rescue> ", 30.0, start=p)

    p = ctx.mark()
    s.send_guest("echo bad rtos\x01" + "\x1b[C" * 5 + "\x1b[3~" * 4
                 + "good \x05 drop\x17\x7f\n")
    s.expect("\ngood rtos", 30.0, start=p)
    s.expect("rescue> ", 30.0, start=p)

    p = ctx.mark()
    s.send_guest("junk\x15echo keep-drop\x1b[D\x1b[D\x1b[D\x1b[D\x1b[D\x0b\x0c\n")
    s.expect("\x1b[2J\x1b[H", 30.0, start=p)
    cls_end = s.buf.index(b"\x1b[2J\x1b[H", p) + len(b"\x1b[2J\x1b[H")
    s.expect("\nkeep", 30.0, start=cls_end)
    s.expect("rescue> ", 30.0, start=cls_end)
    assert b"drop" not in s.buf[cls_end:], s.buf[cls_end:]

    for line, want in (("echo rthist1", "\nrthist1"),
                       ("echo rthist2", "\nrthist2")):
        p = recipes.shell_line(ctx.s, line)
        s.expect(want, 30.0, start=p)
        s.expect("rescue> ", 30.0, start=p)
    p = ctx.mark()
    s.send("echo cancel\x03")
    s.expect("^C", 30.0, start=p)
    s.expect("rescue> ", 30.0, start=p)
    p = ctx.mark()
    s.send("\x1b[A\n")
    s.expect("\nrthist2", 30.0, start=p)
    s.expect("rescue> ", 30.0, start=p)
    p = ctx.mark()
    s.send_guest("echo rtdraft\x1b[A\x1b[B\n")
    s.expect("\nrtdraft", 30.0, start=p)
    s.expect("rescue> ", 30.0, start=p)

    p = ctx.mark()
    s.send_guest("a" * 100 + "\n")
    s.expect("line too long, discarded", 30.0, start=p)
    s.expect("rescue> ", 30.0, start=p)

    p = recipes.shell_line(s, "retry")
    s.expect("ash> ", 30.0, start=p)
    p = recipes.shell_line(ctx.s, "rtctl sleep 9")
    s.expect("sleeping...", 30.0, start=p)
    s.send(b"\x03")
    s.expect("^C", 30.0, start=p)
    s.expect("ash> ", 30.0, start=p)
    assert b"slept (rtos sleep)" not in s.buf[p:], s.buf[p:]


@gate("08.rtos.yield_resume", "HVC#2 yield -> PAUSED -> vmrun resume -> HVC#4 host handback + vmstat",
      fixture="vm0", isolated=True)
def gate_rtos_yield_resume(ctx):
    s = ctx.s
    p = recipes.shell_line(ctx.s, "rtctl yield")
    s.expect("yielding...", 30.0, start=p)
    s.expect("yielded -> PAUSED", 30.0, start=p)
    pos = ctx.mark()
    s.send("vmrun 0\n")
    s.expect("[vm0] resumed", 45.0, start=pos)

    recipes.attach_vm(s, 0, "\r\nash> ", pre_sleep_s=0.0,
                      wake_retries=6, timeout_s=25.0)
    p = recipes.shell_line(ctx.s, "rtctl host", approve=True)
    s.expect("console -> host", 30.0, start=p)
    p = recipes.shell_line(ctx.s, "vmstat")
    s.expect("preempts: ", 45.0, start=p)
    if not re.search(rb"preempts: (\d+)", s.buf[p:]):
        raise AssertionError("vmstat unparseable: %r" % s.buf[p:][-200:])


@gate("09.rtos.sync_sem_queue", "semdemo 8/8, eventdemo AND/OR, queuedemo 16/16 blocking handoff",
      fixture="vm0")
def gate_rtos_sync_sem_queue(ctx):
    s = ctx.s
    p = recipes.shell_line(ctx.s, "rttest demo sem")
    s.expect("semdemo: ring done (8/8)", 60.0, start=p)
    if s.buf[p:].count(b"semdemo: p") != 8 or s.buf[p:].count(b"semdemo: c") != 8:
        raise AssertionError("semdemo item counts wrong (p=%d c=%d): %r"
                             % (s.buf[p:].count(b"semdemo: p"),
                                s.buf[p:].count(b"semdemo: c"),
                                s.buf[p:][-200:]))

    p = recipes.shell_line(ctx.s, "rttest demo event")
    s.expect("evt: waiter fired flags=0x5", 90.0, start=p)
    s.expect("evt: OR fired flags=0x8", 45.0, start=p)
    w = s.buf[p:]
    a = w.index(b"evt: waiter fired flags=0x5")
    if w.index(b"evt: A set (waiter stays)") > a:
        raise AssertionError("AND waiter woke before both bits: %r" % w[-300:])

    p = recipes.shell_line(ctx.s, "rttest demo queue")
    s.expect("q: ring full, sender blocked", 60.0, start=p)
    s.expect("q: done 16/16", 60.0, start=p)
    w = s.buf[p:]
    if w.count(b"q: sent ") < 16 or w.count(b"q: got ") < 16:
        raise AssertionError("queue 16-msg chain incomplete: %r" % w[-300:])


@gate("10.rtos.mutex", "mutex mid-hold ps (BLOCK/SLEEP), block-wake order, recursion, non-owner denial",
      fixture="vm0")
def gate_rtos_mutex(ctx):
    s = ctx.s
    p_md = ctx.mark()
    s.send_guest("rttest demo mutex\n")
    s.expect("mutex: contender locked", 30.0, start=p_md)

    found_mid = False
    for attempt in range(2):
        p_ps = ctx.mark()
        s.send("rtctl ps\n")
        s.expect("ps: task table", 30.0, start=p_ps)
        s.expect("ash> ", 30.0, start=p_ps)
        w_ps = s.buf[p_ps:]
        if b"waiter prio 8  BLOCK" in w_ps and b"contender prio 6  SLEEP" in w_ps:
            found_mid = True
            break
        if attempt == 0:
            time.sleep(0.3)
    if not found_mid:
        raise AssertionError("ps mid-hold rows missing (waiter BLOCK/contender SLEEP): %r"
                             % s.buf[p_md:][-300:])

    s.expect("mutex: waiter done", 60.0, start=p_md)
    w = s.buf[p_md:]
    i = w.index(b"mutex: contender unlocking")
    if w.index(b"mutex: waiter locked (after block)", i) <= i:
        raise AssertionError("waiter locked before contender unlock: %r" % w[-300:])
    if b"mutex: give denied (not owner)" not in w or \
            b"mutex: recursive take 2 ok" not in w:
        raise AssertionError("mutex denial/recursion needles missing: %r" % w[-300:])


@gate("11.rtos.pi", "pidemo: priority inheritance starvation reversal (low 9->6->9, high got lock)",
      fixture="vm0")
def gate_rtos_pi(ctx):
    p = recipes.shell_line(ctx.s, "rttest demo pi")
    ctx.s.expect("pi: low restored prio 9", 60.0, start=p)
    ctx.s.expect("pi: mid done", 45.0, start=p)
    w = ctx.s.buf[p:]
    a = w.index(b"pi: mid spinning")
    if w.index(b"pi: low done (boosted)") < a:
        raise AssertionError("low done before mid spin (PI proof broken): %r"
                             % w[-300:])
    for needle in (b"pi: low in CS at prio 9",
                   b"pi: low running at prio 6 (boosted)",
                   b"pi: high got lock (after boost)"):
        if needle not in w:
            raise AssertionError("pidemo needle missing %r: %r"
                                 % (needle, w[-300:]))


@gate("12.rtos.timeout_pi", "tmodemo: timeout face full arc (PI 14->9->14)",
      fixture="vm0", weight=2, timeout_s=180.0)
def gate_rtos_timeout_pi(ctx):
    p = recipes.shell_line(ctx.s, "rttest demo tmo")
    ctx.s.expect("tmo: a done", 135.0, start=p)
    w = ctx.s.buf[p:]
    for needle in (b"tmo: sem nowait ret=-2", b"tmo: q send ret=-2",
                   b"tmo: sem timeout ret=-2", b"tmo: sem got ret=0",
                   b"tmo: mutex timeout ret=-2", b"tmo: q drain 4 ret=0",
                   b"tmo: q recv timeout ret=-2", b"tmo: b done"):
        if needle not in w:
            raise AssertionError("tmodemo needle missing: %r" % needle)
    i9 = w.find(b"tmo: c prio 9")
    i14 = w.find(b"tmo: mutex timeout")
    i14b = w.find(b"tmo: c prio 14", i14)
    if not (0 <= i9 < i14 < i14b):
        raise AssertionError("PI arc order broken (boost->timeout->recover): %r"
                             % w[:200])


@gate("13.rtos.fp_lazy", "fpdual per-task SIMD frames exact + fpstat lazy FP saves << switches",
      fixture="vm0", timeout_s=150.0)
def gate_rtos_fp_lazy(ctx):
    p = recipes.shell_line(ctx.s, "rttest fpdual")
    ctx.s.expect("fpdual: B OK: 250000250000", 90.0, start=p)
    if b"fpdual: A OK: 500000500000" not in ctx.s.buf[p:]:
        raise AssertionError("fpdual A missing: %r" % ctx.s.buf[p:][-300:])

    p = recipes.shell_line(ctx.s, "rtctl fpstat")
    ctx.s.expect("fp-saves", 45.0, start=p)
    m = re.search(rb"lazy: (\d+) switches, (\d+) fp-saves", ctx.s.buf[p:])
    if not m:
        raise AssertionError("fpstat format: %r" % ctx.s.buf[p:][-120:])
    n_sw, n_sv = int(m.group(1)), int(m.group(2))
    if not (0 < n_sv < n_sw):
        raise AssertionError("fpstat M<<N broken: %d saves / %d switches"
                             % (n_sv, n_sw))


@gate("14.rtos.smp_ipi", "smpstat GICR1 en=0x08000001, smpdemo interleave, ipidemo SGI roundtrips",
      fixture="vm0", timeout_s=180.0)
def gate_rtos_smp_ipi(ctx):
    s = ctx.s
    p = recipes.shell_line(ctx.s, "rtctl smpstat")
    s.expect("smp: cpu1 gicr1_en=", 30.0, start=p)
    m = re.search(rb"smp: cpu1 gicr1_en=(\d+)", s.buf[p:])
    if not m or int(m.group(1)) != 0x08000001:
        raise AssertionError(
            "secondary frame1 ISENABLER0 readback bad: %r (boot line seen: %s)"
            % (s.buf[p:][-300:], b"cpu1: online (rtos psci)" in s.buf))

    p = recipes.shell_line(ctx.s, "rttest demo smp")
    s.expect("cpu0: done=", 60.0, start=p)
    s.expect("cpu1: done=", 60.0, start=p)
    w = s.buf[p:]
    c0, c1 = w.count(b"cpu0: n="), w.count(b"cpu1: n=")
    m0 = len(re.findall(rb"cpu0: n=(\d+)", w))
    m1 = len(re.findall(rb"cpu1: n=(\d+)", w))
    if c1 < 2 or c0 < 2 or c1 != m1 or c0 != m0:
        raise AssertionError("smpdemo interleave/torn (cpu0 %d/%d, cpu1 %d/%d): %r"
                             % (c0, m0, c1, m1, w[:400]))

    p = recipes.shell_line(ctx.s, "rttest demo ipi")
    s.expect("ipi: rx0=", 90.0, start=p)
    s.expect("ipi: sleeper done", 120.0, start=p)
    w = s.buf[p:]
    m = re.search(rb"ipi: rx0=(\d+) roundtrips", w)
    if not m or int(m.group(1)) < 20:
        raise AssertionError("ipi roundtrips < 20: %r" % w[:300])
    if w.count(b"ipi: cpu1 awake") != 3:
        raise AssertionError("sleeper wakes != 3: %r" % w[:400])
    if re.search(rb"rtos: alive", w):
        raise AssertionError("spontaneous heartbeat inside ipidemo window: %r"
                             % w[:200])


@gate("15.rtos.fp_smp", "fpsmp: per-CPU FP frames both exact",
      fixture="vm0", timeout_s=150.0)
def gate_rtos_fp_smp(ctx):
    p = recipes.shell_line(ctx.s, "rttest fpsmp")
    ctx.s.expect("fpsmp: cpu0 A OK: 500000500000", 120.0, start=p)
    ctx.s.expect("fpsmp: cpu1 B OK: 250000250000", 120.0, start=p)


@gate("16.rtos.stack_guard", "stkdemo margin + ps stk col, lowdemo lowmargin warn once + magic ok",
      fixture="vm0")
def gate_rtos_stack_guard(ctx):
    p = recipes.shell_line(ctx.s, "rttest demo stk")
    ctx.s.expect("stkdemo: dived", 45.0, start=p)
    ctx.s.send("rtctl stackcheck\n")
    ctx.s.expect("stk: magic ok", 30.0, start=p)
    w = ctx.s.buf[p:]
    m = re.search(rb"stk: deepdiver margin (\d+)", w)
    m2 = re.search(rb"stk: shell margin (\d+)", w)
    if not m or not m2 or int(m.group(1)) >= int(m2.group(1)) \
            or int(m.group(1)) > 1000:
        raise AssertionError("deepdiver margin judge: %r" % w[:300])
    p2 = recipes.shell_line(ctx.s, "rtctl ps")
    ctx.s.expect("ps: task table", 30.0, start=p2)
    h = ctx.s.buf.index(b"ps: task table", p2) + len(b"ps: task table")
    ctx.s.expect(" stk ", 5.0, start=h)
    if b" stk " not in ctx.s.buf[h:]:
        raise AssertionError("ps missing stk column: %r" % ctx.s.buf[h:][-200:])

    p3 = recipes.shell_line(ctx.s, "rttest demo low")
    ctx.s.expect("lowdemo: done", 60.0, start=p3)
    if ctx.s.buf[p3:].count(b"stk: lowmargin lowrunner") != 1:
        raise AssertionError("lowmargin warn count != 1: %r"
                             % ctx.s.buf[p3:][:300])
    p4 = recipes.shell_line(ctx.s, "rtctl stackcheck")
    ctx.s.expect("stk: magic ok", 30.0, start=p4)


@gate("17.rtos.swtimer", "swtdemo: oneshot x1 + periodic x3 self-stop + cancel",
      fixture="vm0")
def gate_rtos_swtimer(ctx):
    p = recipes.shell_line(ctx.s, "rttest demo swt")
    ctx.s.expect("swt: done", 75.0, start=p)
    end = time.time() + 1.5
    while time.time() < end:
        try:
            ctx.s.recv(0.2)
        except socket.timeout:
            pass
    w = ctx.s.buf[p:]
    for needle in (b"swt: periodic 1", b"swt: periodic 2",
                   b"swt: periodic 3", b"swt: periodic stopped",
                   b"swt: oneshot fired", b"swt: cancelled", b"swt: done"):
        if needle not in w:
            raise AssertionError("swtdemo needle missing: %r" % needle)
    if w.count(b"swt: oneshot fired") != 1:
        raise AssertionError("oneshot fired %dx: %r"
                             % (w.count(b"swt: oneshot fired"), w[:300]))
    if len(re.findall(rb"swt: periodic \d", w)) != 3:
        raise AssertionError("periodic fired %dx: %r"
                             % (len(re.findall(rb"swt: periodic \d", w)),
                                w[:400]))
    if b"swt: late" in w:
        raise AssertionError("cancelled timer fired: %r" % w[-200:])
    if not (w.find(b"swt: periodic 1") < w.find(b"swt: cancelled")
            < w.find(b"swt: oneshot fired")
            < w.find(b"swt: periodic 3")
            < w.find(b"swt: periodic stopped")):
        raise AssertionError("swtdemo order broken: %r" % w[:300])


@gate("18.rtos.irq_chain", "irqdemo: registry chain, uart slot restored, shell alive",
      fixture="vm0")
def gate_rtos_irq_chain(ctx):
    p = recipes.shell_line(ctx.s, "rttest demo irq")
    time.sleep(0.1)
    ctx.s.send("x\n")
    ctx.s.expect("irqdemo: done", 45.0, start=p)
    m = re.search(rb"irq: chained (\d+)", ctx.s.buf[p:])
    if not m or int(m.group(1)) < 1:
        raise AssertionError("irq chain count < 1: %r" % ctx.s.buf[p:][:300])
    p2 = recipes.shell_line(ctx.s, "rtctl ps")
    ctx.s.expect("ps: task table", 30.0, start=p2)


def _check_wx_fault(output: bytes, name: bytes, ec: int) -> None:
    # Match the child that actually faulted, including the RX/RW target VA.
    target = re.search(rb"secprobe: target " + name + rb" va=(\d+)\r?\n", output)
    assert target, "missing W^X target: %r" % name
    va = int(target[1])
    block = output[target.end():].partition(b"secprobe: target ")[0]
    fault = re.search(
        rb"EL0 fault: pid=(\d+)\r?\nEL0 fault: esr=0x([0-9a-f]+)\r?\n"
        rb"EL0 fault: elr=0x([0-9a-f]+)\r?\nEL0 fault: far=0x([0-9a-f]+)\r?\n", block)
    assert fault, "missing EL0 fault: %r" % block
    assert b"secprobe: reaped pid=" + fault[1] + b" status=139" in block[fault.end():]
    esr, elr, far = (int(value, 16) for value in fault.groups()[1:])
    assert ((esr >> 26) & 0x3f) == ec and (esr & 0x3f) == 0x0f, hex(esr)
    assert not (esr & (1 << 10)) and far == va, (hex(esr), hex(far), hex(va))
    if ec == 0x24:
        assert esr & (1 << 6), "expected a write fault"
    else:
        assert elr == va, "instruction abort at unexpected PC: %#x" % elr


@gate("19.rtos.uaccess_wx", "secprobe: EL0 uaccess bounds, fault recovery and Stage-1 W^X/TLBI",
      fixture="vm0")
def gate_rtos_uaccess_wx(ctx):
    p = recipes.shell_line(ctx.s, "rttest secprobe", approve=True)
    ctx.s.expect("secprobe: target exec-from-RW", 30.0, start=p)
    target = ctx.s.buf.index(b"secprobe: target exec-from-RW", p)
    ctx.s.expect("ash> ", 30.0, start=target)
    output = ctx.s.buf[p:]
    for proof in (b"range checks ok", b"uaccess fixup ok", b"syscall EFAULT ok",
                  b"stage-1 W^X and TLBI ok"):
        assert b"secprobe: " + proof in output, proof
    _check_wx_fault(output, b"write-to-RX", 0x24)
    _check_wx_fault(output, b"exec-from-RW", 0x20)
    p2 = recipes.shell_line(ctx.s, "rtctl ps")
    ctx.s.expect("ps: task table", 30.0, start=p2)
    ctx.s.expect("ash> ", 30.0, start=p2)
