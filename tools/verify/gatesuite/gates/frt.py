# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""EL2 FRT static major-frame budget enforcement gate."""

from __future__ import annotations

import os
import re
import time

from .. import recipes, serial
from ..registry import gate

_FRAME_RE = re.compile(rb"frt: frame=(\d+)ms \((\d+) ticks\)")
_VM_FRT_RE = re.compile(
    rb"vm(\d+): budget=(\d+) used=(\d+) throttled=(\d+) load=(\d+)%"
)


def _read_vmstat(s) -> tuple[int, int, dict[int, tuple[int, int, int, int]], bytes]:
    p = s.mark()
    s.send("vmstat\n")
    s.expect("frt: frame=", 30.0, start=p)
    s.expect("vm2: budget=", 30.0, start=p)
    s.expect("hypervisor> ", 30.0, start=p)
    out = s.buf[p:]

    fm = _FRAME_RE.search(out)
    assert fm, "missing frt frame header in vmstat: %r" % out[-400:]
    frame_ms = int(fm.group(1))
    frame_ticks = int(fm.group(2))

    stats: dict[int, tuple[int, int, int, int]] = {}
    for m in _VM_FRT_RE.finditer(out):
        vm_id = int(m.group(1))
        stats[vm_id] = (
            int(m.group(2)),
            int(m.group(3)),
            int(m.group(4)),
            int(m.group(5)),
        )
    for vm_id in (0, 1, 2):
        assert vm_id in stats, "missing vm%d FRT line in vmstat: %r" % (
            vm_id, out[-400:])
    return frame_ms, frame_ticks, stats, out


@gate("59.host.frt_budget_enforce",
      "EL2 FRT budget throttles spinning guest and increments vmstat counters",
      fixture="host", isolated=True, timeout_s=120.0)
def gate_frt_budget_enforce(ctx):
    s = ctx.s

    frame_ms, frame_ticks, base, _ = _read_vmstat(s)
    assert frame_ms == 100 and frame_ticks == 10, (
        "unexpected FRT frame: %dms (%d ticks)" % (frame_ms, frame_ticks))
    assert base[0][0] == 5 and base[1][0] == 4 and base[2][0] == 9, (
        "unexpected static FRT budgets: %r" % (base,))
    base_budget, base_used, base_throttled, base_load = base[1]
    assert base_used == 0 and base_throttled == 0 and base_load == 0, (
        "non-zero idle VM1 FRT baseline: %r" % (base[1],))

    recipes.vm1_ready(s, ctx.env)
    p_spin = ctx.mark()
    s.send("spin\n")
    s.expect("spinning...", 30.0, start=p_spin)

    p_esc = ctx.mark()
    recipes.escape_to_host(s)
    s.expect("hypervisor> ", 15.0, start=p_esc)

    first_throttled: int | None = None
    latest_throttled = base_throttled
    max_used = base_used
    max_load = base_load
    last_stats = base
    deadline = time.time() + 15.0

    while time.time() < deadline:
        # Step by 130 ms (non-divisor of the 100 ms major frame) to sample
        # across distinct frame phases rather than locking to frame rollover.
        time.sleep(0.13)
        f_ms, f_ticks, st, out = _read_vmstat(s)
        assert f_ms == frame_ms and f_ticks == frame_ticks, (
            "FRT frame parameters changed: %dms (%d ticks)" % (f_ms, f_ticks))
        assert b"[1] VM_RUNNING" in out, (
            "VM1 left VM_RUNNING unexpectedly: %r" % out[-400:])
        assert st[0][2] == 0 and st[2][2] == 0, (
            "idle peers unexpectedly throttled: vm0=%r vm2=%r"
            % (st[0], st[2]))

        budget, used, throttled, load = st[1]
        assert budget == base_budget, (
            "VM1 budget changed: %d -> %d" % (base_budget, budget))
        assert throttled >= latest_throttled, (
            "VM1 throttled counter regressed: %d -> %d"
            % (latest_throttled, throttled))

        if used > max_used:
            max_used = used
        if load > max_load:
            max_load = load
        if first_throttled is None and throttled > base_throttled:
            first_throttled = throttled
        latest_throttled = throttled
        last_stats = st

        if (first_throttled is not None
                and latest_throttled > first_throttled
                and max_used >= base_budget
                and max_load > base_load):
            break

    assert first_throttled is not None and latest_throttled > first_throttled, (
        "VM1 throttle count did not increment across frames: "
        "base=%d first=%r latest=%d last=%r"
        % (base_throttled, first_throttled, latest_throttled, last_stats[1]))
    assert max_used >= base_budget, (
        "VM1 used ticks never reached budget %d (max_used=%d, last=%r)"
        % (base_budget, max_used, last_stats[1]))
    assert 0 < max_load <= 100, (
        "VM1 load%% out of expected active range (max_load=%d, last=%r)"
        % (max_load, last_stats[1]))

    # Host shell must remain responsive while the spinning guest is throttled.
    serial.token_echo(s, "FRT%d" % os.getpid())

    p_kill = ctx.mark()
    s.send("vmkill 1\n")
    s.expect("killed", 30.0, start=p_kill)
    s.expect("hypervisor> ", 15.0, start=p_kill)
    _, _, _, out_after = _read_vmstat(s)
    assert b"[1] VM_DEAD" in out_after, (
        "VM1 not VM_DEAD after vmkill: %r" % out_after[-400:])
