# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Observability, logging, health, lifecycle, 3rd-party and forensics gates on VM0."""

from __future__ import annotations

import re
import struct

from .. import recipes
from ..registry import gate


@gate("43.obs.log_slog", "vm0 slog dual-source, rotation (/var/log/slog.1), klog flush, logdemo & loglevel",
      fixture="vm0", isolated=True, artifacts=("elf", "busybox"), timeout_s=300.0)
def gate_obs_log_slog(ctx):
    s = ctx.s

    p1 = recipes.shell_line(s, "rttest demo slog", approve=True)
    s.expect("slog: dumped 3 lines", 120.0, start=p1)
    s.expect("slog: [W] slog-two-warn", 30.0, start=p1)
    recipes.shell_line(s, "rtctl logctrl flush")
    s.expect("logctrl: flushed, kcursor ", 120.0, start=p1)
    recipes.shell_line(s, "/bin/busybox cat /var/log/slog")
    s.expect("S [E] slog-three-err", 120.0, start=p1)

    p2 = recipes.shell_line(s, "rttest demo log 16")
    s.expect("ratelimit pass=3 suppressed=7", 120.0, start=p2)
    recipes.shell_line(s, "rtctl logctrl flush")
    s.expect("logctrl: flushed, kcursor ", 120.0, start=p2)
    recipes.shell_line(s, "rtctl logctrl stat")
    s.expect("/var/log/slog.1", 120.0, start=p2)

    p3 = recipes.shell_line(s, "rttest demo log")
    s.expect("logdemo err line 1", 120.0, start=p3)
    s.expect("ratelimit pass=3 suppressed=7", 120.0, start=p3)
    if b"logdemo dbg line" in s.buf[p3:]:
        raise AssertionError("vm0 logdemo: dbg visible at default INF: %r"
                             % s.buf[p3:][-300:])
    recipes.shell_line(s, "rtctl logctrl flush")
    s.expect("logctrl: flushed, kcursor ", 120.0, start=p3)
    recipes.shell_line(s, "/bin/busybox cat /var/log/slog")
    s.expect("logdemo err line 1", 120.0, start=p3)
    s.expect("log core up, mods=3", 60.0, start=p3)

    p4 = recipes.shell_line(s, "rtctl loglevel elog dbg")
    s.expect("loglevel: elog dbg", 60.0, start=p4)
    recipes.shell_line(s, "rtctl logmods")
    s.expect("elog: dbg", 60.0, start=p4)


@gate("44.obs.svc_governor", "svcdemo: manifest parse, ready gate, waitpid respawn cap, governed chain",
      fixture="vm0", timeout_s=240.0)
def gate_obs_svc_governor(ctx):
    s = ctx.s
    if b"svc: marker start" not in s.buf or b"svc: gated gate open" not in s.buf:
        raise AssertionError("boot governor chain absent")
    p = recipes.shell_line(s, "rttest demo svc", approve=True)
    s.expect("svc: marker start", 120.0, start=p)
    s.expect("svc: gated gate /tmp/init40", 60.0, start=p)
    s.expect("svc: gated gate open", 60.0, start=p)
    s.expect("svc: gated exited", 120.0, start=p)
    s.expect("svc: beater restart", 120.0, start=p)
    s.expect("svc: beater giving up", 120.0, start=p)
    s.expect("svc: governed", 120.0, start=p)


@gate("45.obs.ham", "ham: entity register -> HEALTHY -> 2-period MISSED -> recover -> slog audit",
      fixture="vm0", isolated=True, artifacts=("elf", "busybox"), weight=4, timeout_s=300.0)
def gate_obs_ham(ctx):
    s = ctx.s
    p1 = recipes.shell_line(s, "rtctl ham add hb1 100", approve=True)
    recipes.shell_line(s, "rtctl hambeat hb1", approve=True)
    recipes.shell_line(s, "rtctl ham ls", approve=True)
    s.expect("ham: added", 120.0, start=p1)
    s.expect("ham: beat", 120.0, start=p1)
    s.expect("hb1: HEALTHY", 120.0, start=p1)

    p2 = recipes.shell_line(s, "rtctl sleep 4")
    recipes.shell_line(s, "rtctl ham ls", approve=True)
    recipes.shell_line(s, "rtctl hambeat hb1", approve=True)
    recipes.shell_line(s, "rtctl ham ls", approve=True)
    s.expect("ham: hb1 MISSED", 120.0, start=p2)
    s.expect("hb1: MISSED", 120.0, start=p2)
    s.expect("ham: hb1 recovered", 120.0, start=p2)
    s.expect("hb1: HEALTHY", 120.0, start=p2)

    p3 = recipes.shell_line(s, "rtctl logctrl flush")
    s.expect("logctrl: flushed", 120.0, start=p3)
    recipes.shell_line(s, "/bin/busybox cat /var/log/slog")
    s.expect("ham hb1 missed", 120.0, start=p3)


@gate("46.obs.coredump", "threaded coreparse + gcore ELF64 + health crashes 2 + retained panic summary",
      fixture="vm0", isolated=True, weight=1, timeout_s=420.0)
def gate_obs_coredump(ctx):
    s = ctx.s
    p_sig = recipes.shell_line(s, "rttest demo sigq", approve=True)
    s.expect("sigq: default terminate 140 ok", 60.0, start=p_sig)

    p_crash = recipes.shell_line(s, "rttest demo crash", approve=True)
    s.expect("crashdemo: child running", 120.0, start=p_crash)
    s.expect("crash: core dumped /var/core/core.", 120.0, start=p_crash)
    m = re.search(rb"core dumped /var/core/core\.(\d+)", s.buf[p_crash:])
    if not m:
        raise AssertionError("core dump line unparseable")
    core_pid = m.group(1).decode()
    s.expect("crash: reaped code=139 ok", 60.0, start=p_crash)
    s.expect("crashdemo: done", 45.0, start=p_crash)

    p_info = recipes.shell_line(s, "rtctl crashinfo", approve=True)
    s.expect("crash: ", 45.0, start=p_info)
    s.expect("far 0x4f000000", 60.0, start=p_info)
    s.expect("pc=0x", 45.0, start=p_info)

    p_cp = recipes.shell_line(s, "/bin/coreparse /var/core/core.%s" % core_pid)
    s.expect(("coredump: pid=%s cursig=11 pc=0x" % core_pid).encode(),
             60.0, start=p_cp)
    s.expect("coredump: threads=2 auxv=4096 loads=1", 45.0, start=p_cp)
    s.expect("far=0x4f000000", 45.0, start=p_cp)
    s.expect("coredump: frames=1 0x", 45.0, start=p_cp)

    p_gc = recipes.shell_line(s, "rtctl gcore /var/core/core.%s" % core_pid)
    s.expect("gcore: done ", 90.0, start=p_gc)
    core = bytearray()
    for ln in s.buf[p_gc:].split(b"\n"):
        ln = ln.strip(b"\r")
        if not ln.startswith(b"gcore: "):
            continue
        body = ln[len(b"gcore: "):]
        parts = body.split(b":", 1)
        if len(parts) != 2:
            continue
        try:
            off = int(parts[0])
        except ValueError:
            continue
        if off != len(core):
            continue
        for h in parts[1].split():
            core.append(int(h, 16))
    if core[0:4] != b"\x7fELF":
        raise AssertionError("reassembled core bad magic (%r)" % bytes(core[0:6]))
    et = core[16] | (core[17] << 8)
    em = core[18] | (core[19] << 8)
    if et != 4 or em != 183:
        raise AssertionError("e_type/e_machine %d/%d != 4/183" % (et, em))
    header = struct.unpack_from("<16sHHIQQQIHHHHHH", core)
    if header[0][:7] != b"\x7fELF\x02\x01\x01" or header[3:] != (
            1, 0, 64, 0, 0, 64, 56, 2, 0, 0, 0):
        raise AssertionError(f"ELF64 header wrong {header}")
    note = struct.unpack_from("<II6Q", core, 64)
    load = struct.unpack_from("<II6Q", core, 120)
    end = 176 + note[5]
    if note != (4, 0, 176, 0, 0, note[5], 0, 4) or end >= len(core):
        raise AssertionError(f"PT_NOTE wrong {note}")
    pos, threads, aux, ext = 176, [], [], []
    while pos < end:
        namesz, size, kind = struct.unpack_from("<III", core, pos)
        if namesz != 5 or core[pos + 12:pos + 17] != b"CORE\x00":
            raise AssertionError("wrong note owner")
        pos += 20
        if pos + size > end:
            raise AssertionError("note crosses segment")
        if kind == 1 and size == 392:
            sig = struct.unpack_from("<I", core, pos)[0]
            cur = struct.unpack_from("<H", core, pos + 12)[0]
            tid = struct.unpack_from("<I", core, pos + 32)[0]
            sp, pc = struct.unpack_from("<QQ", core, pos + 360)
            if not sp or not pc or cur != sig:
                raise AssertionError("invalid thread registers or signal")
            threads.append((tid, sig, sp, pc))
        elif kind == 6 and size == 32:
            aux.append(struct.unpack_from("<4Q", core, pos))
        elif kind == 0x50000064 and size == 72:
            ext.append(struct.unpack_from("<QQ", core, pos + 16))
        else:
            raise AssertionError(f"unexpected note {kind}/{size}")
        pos += (size + 3) & ~3
    if (pos != end or len(threads) != 2 or threads[0][:2] != (int(core_pid), 11)
            or threads[1][0] <= 256 or threads[1][1] or threads[1][2] == threads[0][2]
            or aux != [(6, 4096, 0, 0)] or ext != [(threads[0][3], 0x4f000000)]):
        raise AssertionError(f"invalid core notes {threads} {aux} {ext}")
    sp = threads[0][2]
    n = min(128, 4096 - sp % 4096)
    if load != (1, 4, end, sp, 0, n, n, 1) or end + n != len(core):
        raise AssertionError(f"invalid stack segment {load}")
    if not any(core[end:]):
        raise AssertionError("empty stack image")

    p_h = recipes.shell_line(s, "rtctl health")
    s.expect("health: uptime ", 60.0, start=p_h)
    s.expect("tick, tasks ", 30.0, start=p_h)
    s.expect(", procs ", 30.0, start=p_h)
    s.expect("fp-saves ", 30.0, start=p_h)
    s.expect("cparts 1", 30.0, start=p_h)
    s.expect("mparts 0", 30.0, start=p_h)
    s.expect("crashes 2", 30.0, start=p_h)
    s.expect("xvm seq ", 30.0, start=p_h)

    p = recipes.shell_line(s, "rttest demo log 16")
    s.expect("logdemo err line 1", 60.0, start=p)
    p = recipes.shell_line(s, "rttest overflow", approve=True)
    s.expect("kdump: magic=0x504d444b crc32=ok", 60.0, start=p)
    s.expect("tail=0x400", 10.0, start=p)
    s.expect("rtos panic: stack overflow", 10.0, start=p)
    saved = re.search(rb"kdump: task=0x[0-9a-f]+ cpu=0x[01] el=0x4 pc=0x4[0-9a-f]{7}"
                      rb" tail=0x400\r?\nkdump: crc32=0x[0-9a-f]+", s.buf[p:])
    if not saved:
        raise AssertionError("missing panic registers or checksum")
    recipes.escape_pump(s, "console -> host (escape)", timeout_s=30.0)
    p = recipes.shell_line(s, "vmkill 0")
    s.expect("killed (host authority)", 45.0, start=p)
    recipes.vm0_ready(s, ctx.env, attach=True)
    p = recipes.shell_line(s, "rtctl kdump", approve=True)
    s.expect("kdump: magic=0x504d444b crc32=ok", 45.0, start=p)
    s.expect(saved.group(0), 10.0, start=p)
    s.expect("kdump: task name=overflower", 10.0, start=p)
    s.expect("logdemo err line 1", 10.0, start=p)
    s.expect("kdump: end", 10.0, start=p)


@gate("47.obs.psci_lifecycle", "pscidemo AFFINITY_INFO, vmstat quanta, SYSTEM_RESET reboot, SYSTEM_OFF",
      fixture="vm0", isolated=True, timeout_s=300.0)
def gate_obs_psci_lifecycle(ctx):
    s = ctx.s
    p = recipes.shell_line(s, "rttest demo psci", approve=True)
    s.expect("psci: aff vcpu0=0 vcpu1=0 invalid=4294967293", 120.0, start=p)

    recipes.escape_pump(s, "hypervisor> ", timeout_s=25.0)
    p = recipes.shell_line(s, "vmstat")
    s.expect("quanta: vm0=", 60.0, start=p)

    recipes.attach_vm(s, 0, "\r\nash> ", wake_retries=6, timeout_s=25.0)
    p_reset = recipes.shell_line(s, "rttest pscireset", approve=True)
    s.expect("psci: resetting", 120.0, start=p_reset)
    s.expect("vm0: system reset (psci)", 120.0, start=p_reset)
    s.expect("cpu1: online (rtos psci)", 120.0, start=p_reset)

    recipes.attach_vm(s, 0, "\r\nash> ", wake_retries=6, timeout_s=25.0)
    p_off = recipes.shell_line(s, "rttest pscioff", approve=True)
    s.expect("psci: powering off", 120.0, start=p_off)
    s.expect("vm0: system off (psci)", 120.0, start=p_off)
    recipes.wake_host(s, timeout_s=25.0)
    p_stat = recipes.shell_line(s, "vmstat")
    s.expect("VM_DEAD", 60.0, start=p_stat)


@gate("48.obs.vm0_teardown", "rtos exit -> VM_DEAD, revive vm0, stack overflow panic + vmkill 0",
      fixture="vm0", isolated=True, weight=1, timeout_s=240.0)
def gate_obs_vm0_teardown(ctx):
    s = ctx.s
    p = recipes.shell_line(s, "rtctl vm-exit", approve=True)
    s.expect("vm0: VM_DEAD", 45.0, start=p)

    recipes.wake_host(s, timeout_s=25.0)
    recipes.vm0_ready(s, ctx.env, attach=True)

    p = recipes.shell_line(s, "rtctl smpstat")
    s.expect("smp: cpu1 gicr1_en=", 30.0, start=p)
    m = re.search(rb"smp: cpu1 gicr1_en=(\d+)", s.buf[p:])
    if not m or int(m.group(1)) != 0x08000001:
        raise AssertionError("reboot secondary readback bad: %r"
                             % s.buf[p:][-200:])
    p = recipes.shell_line(s, "rttest overflow", approve=True)
    s.expect("rtos panic: stack overflow", 60.0, start=p)
    s.expect("context: tick scan", 5.0, start=p)
    if b"task: overflower" not in s.buf[p:]:
        raise AssertionError("panic did not name overflower: %r"
                             % s.buf[p:][-200:])
    recipes.escape_pump(s, "console -> host (escape)", timeout_s=30.0)
    p = recipes.shell_line(s, "vmkill 0")
    s.expect("killed (host authority)", 45.0, start=p)


@gate("49.obs.af_unix_sock", "sockdemo AF_UNIX round-trip x2 (SOCK_MAX pool reuse) + hello fd co-run",
      fixture="vm0", timeout_s=400.0)
def gate_obs_af_unix_sock(ctx):
    s = ctx.s
    p = recipes.shell_line(s, "/bin/sockdemo")
    s.expect("sockdemo: echo ok <ESHINE57>", 120.0, start=p)
    p = recipes.shell_line(s, "/bin/sockdemo")
    s.expect("sockdemo: echo ok <ESHINE57>", 120.0, start=p)
    p = recipes.shell_line(ctx.s, "/bin/hello")
    s.expect("musl: hello from /bin/hello", 120.0, start=p)


@gate("50.obs.third_party", "jsontest cJSON services.json, ztest slog deflate/inflate, dbgdemo stub",
      fixture="vm0", timeout_s=400.0)
def gate_obs_third_party(ctx):
    s = ctx.s
    p = recipes.shell_line(s, "/bin/jsontest")
    s.expect("jsontest: services=4", 120.0, start=p)
    s.expect("jsontest: beater mode=respawn max=2", 120.0, start=p)
    s.expect("jsontest: probe mode=probe max=1", 120.0, start=p)

    p = recipes.shell_line(s, "rtctl logctrl flush")
    s.expect("logctrl: flushed, kcursor ", 120.0, start=p)
    p = recipes.shell_line(s, "/bin/ztest")
    s.expect("ztest: inflate match", 120.0, start=p)

    p = recipes.shell_line(s, "rttest demo dbg")
    s.expect("dbg: mdscr quiescent (tcg stub, no trap)", 120.0, start=p)
    s.expect("dbg: pmu id readable (tcg, counters inert)", 120.0, start=p)
    s.expect("dbg: probe mdscr=", 120.0, start=p)


@gate("51.obs.cyclictest", "vm0 cyclictest: wake-latency histogram (9-10ms bucket nonempty, max <= 30ms)",
      fixture="vm0", weight=3, timeout_s=400.0)
def gate_obs_cyclictest(ctx):
    s = ctx.s
    p = recipes.shell_line(s, "/bin/cyclictest")
    s.expect("cyclictest: 200 loops period=10ms", 120.0, start=p)
    maximum = s.expect_line(b"cyclictest: max=", 300.0, start=p)
    rows = re.findall(rb"cyclictest: (\d+-\d+|>=\d+)ms: (\d+)\r*\n", s.buf[p:])
    labels = [f"{i}-{i+1}".encode() for i in range(10)] + [b">=10"]
    if [key for key, _ in rows] != labels or sum(int(n) for _, n in rows) != 200:
        raise AssertionError(f"incomplete wake histogram: {rows!r}")
    if not int(dict(rows)[b"9-10"]):
        raise AssertionError("wake histogram one-tick bucket empty")
    m = re.match(rb"(\d+)us", maximum)
    if not m or int(m.group(1)) > 30000:
        raise AssertionError(f"invalid wake maximum: {maximum!r}")
