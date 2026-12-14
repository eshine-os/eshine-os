# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Observability, logging, health, lifecycle, 3rd-party and forensics gates on VM0."""

from __future__ import annotations

import re

from .. import recipes
from ..registry import gate


def _line(s, text: str) -> int:
    data = text if text.endswith("\n") else text + "\n"
    p = len(s.buf)
    if len(data) > 16:
        s.send_guest(data)
    else:
        s.send(data)
    return p


@gate("43.obs.log_slog", "vm0 slog dual-source, rotation (/var/log/slog.1), klog flush, logdemo & loglevel",
      fixture="vm0", isolated=True, artifacts=("elf", "busybox"), timeout_s=300.0)
def gate_obs_log_slog(ctx):
    s = ctx.s

    p1 = _line(s, "slogdemo")
    s.expect("slog: dumped 3 lines", 120.0, start=p1)
    s.expect("slog: [W] slog-two-warn", 30.0, start=p1)
    _line(s, "logctrl flush")
    s.expect("logctrl: flushed, kcursor ", 120.0, start=p1)
    _line(s, "run /bin/busybox cat /var/log/slog")
    s.expect("S [E] slog-three-err", 120.0, start=p1)

    p2 = _line(s, "logdemo 16")
    s.expect("ratelimit pass=3 suppressed=7", 120.0, start=p2)
    _line(s, "logctrl flush")
    s.expect("logctrl: flushed, kcursor ", 120.0, start=p2)
    _line(s, "logctrl stat")
    s.expect("/var/log/slog.1", 120.0, start=p2)

    p3 = _line(s, "logdemo")
    s.expect("logdemo err line 1", 120.0, start=p3)
    s.expect("ratelimit pass=3 suppressed=7", 120.0, start=p3)
    if b"logdemo dbg line" in s.buf[p3:]:
        raise AssertionError("vm0 logdemo: dbg visible at default INF: %r"
                             % s.buf[p3:][-300:])
    _line(s, "logctrl flush")
    s.expect("logctrl: flushed, kcursor ", 120.0, start=p3)
    _line(s, "run /bin/busybox cat /var/log/slog")
    s.expect("logdemo err line 1", 120.0, start=p3)
    s.expect("log core up, mods=3", 60.0, start=p3)

    p4 = _line(s, "loglevel elog dbg")
    s.expect("loglevel: elog dbg", 60.0, start=p4)
    _line(s, "logmods")
    s.expect("elog: dbg", 60.0, start=p4)


@gate("44.obs.svc_governor", "svcdemo: manifest parse, ready gate, waitpid respawn cap, governed chain",
      fixture="vm0", timeout_s=240.0)
def gate_obs_svc_governor(ctx):
    s = ctx.s
    if b"svc: marker start" not in s.buf or b"svc: gated gate open" not in s.buf:
        raise AssertionError("boot governor chain absent")
    p = _line(s, "svcdemo")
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
    p1 = _line(s, "ham add hb1 100")
    _line(s, "hambeat hb1")
    _line(s, "ham ls")
    s.expect("ham: added", 120.0, start=p1)
    s.expect("ham: beat", 120.0, start=p1)
    s.expect("hb1: HEALTHY", 120.0, start=p1)

    p2 = _line(s, "sleep 4")
    _line(s, "ham ls")
    _line(s, "hambeat hb1")
    _line(s, "ham ls")
    s.expect("ham: hb1 MISSED", 120.0, start=p2)
    s.expect("hb1: MISSED", 120.0, start=p2)
    s.expect("ham: hb1 recovered", 120.0, start=p2)
    s.expect("hb1: HEALTHY", 120.0, start=p2)

    p3 = _line(s, "logctrl flush")
    s.expect("logctrl: flushed", 120.0, start=p3)
    _line(s, "run /bin/busybox cat /var/log/slog")
    s.expect("ham hb1 missed", 120.0, start=p3)


@gate("46.obs.coredump", "crashdemo -> crashinfo -> ELF coreparse + gcore ELF parse + health crashes 2",
      fixture="vm0", isolated=True, weight=1, timeout_s=420.0)
def gate_obs_coredump(ctx):
    s = ctx.s
    p_sig = _line(s, "sigqdemo")
    s.expect("sigq: default terminate 140 ok", 60.0, start=p_sig)

    p_crash = _line(s, "crashdemo")
    s.expect("crashdemo: child running", 120.0, start=p_crash)
    s.expect("crash: core dumped /var/core/core.", 120.0, start=p_crash)
    m = re.search(rb"core dumped /var/core/core\.(\d+)", s.buf[p_crash:])
    if not m:
        raise AssertionError("core dump line unparseable")
    core_pid = m.group(1).decode()
    s.expect("crash: reaped code=139 ok", 60.0, start=p_crash)
    s.expect("crashdemo: done", 45.0, start=p_crash)

    p_info = _line(s, "crashinfo")
    s.expect("crash: ", 45.0, start=p_info)
    s.expect("far 0x4f000000", 60.0, start=p_info)
    s.expect("pc=0x", 45.0, start=p_info)

    p_cp = _line(s, "run /bin/coreparse /var/core/core.%s" % core_pid)
    s.expect(("coredump: pid=%s cursig=11 pc=0x" % core_pid).encode(),
             60.0, start=p_cp)
    s.expect("far=0x4f000000", 45.0, start=p_cp)
    s.expect("coredump: frames=1 0x", 45.0, start=p_cp)

    p_gc = _line(s, "gcore /var/core/core.%s" % core_pid)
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
    phoff = int.from_bytes(core[24:32], "little")
    phentsize = core[54] | (core[55] << 8)
    phnum = core[56] | (core[57] << 8)
    if phoff != 64 or phentsize != 56 or phnum != 1:
        raise AssertionError("phdr header wrong")
    if int.from_bytes(core[64:68], "little") != 4:
        raise AssertionError("phdr[0] not PT_NOTE")
    npos = 120
    namesz = int.from_bytes(core[npos:npos + 4], "little")
    descsz = int.from_bytes(core[npos + 4:npos + 8], "little")
    ntype = int.from_bytes(core[npos + 8:npos + 12], "little")
    if ntype != 1 or namesz != 5 or descsz != 368:
        raise AssertionError("NT_PRSTATUS header wrong (%d/%d/%d)"
                             % (ntype, namesz, descsz))
    dpos = npos + 12 + 8
    si = int.from_bytes(core[dpos:dpos + 4], "little")
    cursig = int.from_bytes(core[dpos + 12:dpos + 14], "little")
    prpid = int.from_bytes(core[dpos + 16:dpos + 20], "little")
    if si != 11 or cursig != 11 or str(prpid) != core_pid:
        raise AssertionError("prstatus sig/pid wrong (%d/%d/%d vs %s)"
                             % (si, cursig, prpid, core_pid))

    p_h = _line(s, "health")
    s.expect("health: uptime ", 60.0, start=p_h)
    s.expect("tick, tasks ", 30.0, start=p_h)
    s.expect(", procs ", 30.0, start=p_h)
    s.expect("fp-saves ", 30.0, start=p_h)
    s.expect("cparts 1", 30.0, start=p_h)
    s.expect("mparts 0", 30.0, start=p_h)
    s.expect("crashes 2", 30.0, start=p_h)
    s.expect("xvm seq ", 30.0, start=p_h)


@gate("47.obs.psci_lifecycle", "pscidemo AFFINITY_INFO, vmstat quanta, SYSTEM_RESET reboot, SYSTEM_OFF",
      fixture="vm0", isolated=True, timeout_s=300.0)
def gate_obs_psci_lifecycle(ctx):
    s = ctx.s
    p = _line(s, "pscidemo")
    s.expect("psci: aff vcpu0=0 vcpu1=0 invalid=4294967293", 120.0, start=p)

    recipes.escape_pump(s, "hypervisor> ", timeout_s=25.0)
    p = _line(s, "vmstat")
    s.expect("quanta: vm0=", 60.0, start=p)

    recipes.attach_vm(s, 0, "\r\nrtos> ", wake_retries=6, timeout_s=25.0)
    p_reset = _line(s, "pscireset")
    s.expect("psci: resetting", 120.0, start=p_reset)
    s.expect("vm0: system reset (psci)", 120.0, start=p_reset)
    s.expect("cpu1: online (rtos psci)", 120.0, start=p_reset)

    recipes.attach_vm(s, 0, "\r\nrtos> ", wake_retries=6, timeout_s=25.0)
    p_off = _line(s, "pscioff")
    s.expect("psci: powering off", 120.0, start=p_off)
    s.expect("vm0: system off (psci)", 120.0, start=p_off)
    recipes.wake_host(s, timeout_s=25.0)
    p_ls = _line(s, "vmls")
    s.expect("VM_DEAD", 60.0, start=p_ls)


@gate("48.obs.vm0_teardown", "rtos exit -> VM_DEAD, revive vm0, stack overflow panic + vmkill 0",
      fixture="vm0", isolated=True, weight=1, timeout_s=240.0)
def gate_obs_vm0_teardown(ctx):
    s = ctx.s
    p = _line(s, "exit")
    s.expect("vm0: VM_DEAD", 45.0, start=p)

    recipes.wake_host(s, timeout_s=25.0)
    recipes.vm0_ready(s, ctx.env, attach=True)

    p = _line(s, "smpstat")
    s.expect("smp: cpu1 gicr1_en=", 30.0, start=p)
    m = re.search(rb"smp: cpu1 gicr1_en=(\d+)", s.buf[p:])
    if not m or int(m.group(1)) != 0x08000001:
        raise AssertionError("reboot secondary readback bad: %r"
                             % s.buf[p:][-200:])
    p = _line(s, "overflow")
    s.expect("rtos panic: stack overflow", 60.0, start=p)
    s.expect("context: tick scan", 5.0, start=p)
    if b"task: overflower" not in s.buf[p:]:
        raise AssertionError("panic did not name overflower: %r"
                             % s.buf[p:][-200:])
    recipes.escape_pump(s, "console -> host (escape)", timeout_s=30.0)
    p = _line(s, "vmkill 0")
    s.expect("killed (host authority)", 45.0, start=p)


@gate("49.obs.af_unix_sock", "sockdemo AF_UNIX round-trip x2 (SOCK_MAX pool reuse) + hello fd co-run",
      fixture="vm0", timeout_s=400.0)
def gate_obs_af_unix_sock(ctx):
    s = ctx.s
    p = _line(s, "run /bin/sockdemo")
    s.expect("sockdemo: echo ok <ESHINE57>", 120.0, start=p)
    p = _line(s, "run /bin/sockdemo")
    s.expect("sockdemo: echo ok <ESHINE57>", 120.0, start=p)
    p = _line(ctx.s, "run /bin/hello")
    s.expect("musl: hello from /bin/hello", 120.0, start=p)


@gate("50.obs.third_party", "jsontest cJSON services.json, ztest slog deflate/inflate, dbgdemo stub",
      fixture="vm0", timeout_s=400.0)
def gate_obs_third_party(ctx):
    s = ctx.s
    p = _line(s, "run /bin/jsontest")
    s.expect("jsontest: services=3", 120.0, start=p)
    s.expect("jsontest: beater mode=respawn max=2", 120.0, start=p)

    p = _line(s, "logctrl flush")
    s.expect("logctrl: flushed, kcursor ", 120.0, start=p)
    p = _line(s, "run /bin/ztest")
    s.expect("ztest: inflate match", 120.0, start=p)

    p = _line(s, "dbgdemo")
    s.expect("dbg: mdscr quiescent (tcg stub, no trap)", 120.0, start=p)
    s.expect("dbg: pmu id readable (tcg, counters inert)", 120.0, start=p)
    s.expect("dbg: probe mdscr=", 120.0, start=p)


@gate("51.obs.cyclictest", "vm0 cyclictest: wake-latency histogram (1-tick dominant, max <= 30ms)",
      fixture="vm0", weight=3, timeout_s=400.0)
def gate_obs_cyclictest(ctx):
    s = ctx.s
    p = _line(s, "run /bin/cyclictest")
    s.expect("cyclictest: 200 loops period=10ms", 120.0, start=p)
    s.expect("cyclictest: 9-10ms: ", 300.0, start=p)
    m = re.search(rb"cyclictest: 9-10ms: (\d+)", s.buf[p:])
    if not m or int(m.group(1)) == 0:
        raise AssertionError("wake histogram one-tick bucket empty: %r"
                             % s.buf[p:][-300:])
    s.expect("cyclictest: max=", 300.0, start=p)
    m = re.search(rb"cyclictest: max=(\d+)us", s.buf[p:])
    if not m or int(m.group(1)) > 30000:
        raise AssertionError("wake max beyond 3-tick sanity bound: %r"
                             % s.buf[p:][-200:])
