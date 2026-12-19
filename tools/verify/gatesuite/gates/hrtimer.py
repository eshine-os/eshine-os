# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""VM0 nanosecond hrtimer, seqlock timekeeper, and CAP_TIME_SET gate."""

from __future__ import annotations

import re

from ..registry import gate


def _line(ctx, text: str) -> int:
    """Send one shell line; return the mark that anchors its output."""
    data = text if text.endswith("\n") else text + "\n"
    p = ctx.mark()
    if len(data) > 16:
        ctx.s.send_guest(data)
    else:
        ctx.s.send(data)
    return p


@gate("67.rtos.hrtimer_subtick",
      "hrtimer sub-tick <10ms wakeup, TIMER_ABSTIME, CLOCK_MONOTONIC, CAP_TIME_SET",
      fixture="vm0", timeout_s=180.0)
def gate_rtos_hrtimer_subtick(ctx):
    s = ctx.s
    p = _line(ctx, "hrtimerdemo")
    s.expect("hrtimer: done", 60.0, start=p)
    out = bytes(s.buf[p:])

    for marker in (
        b"hrtimer: mono strict ok",
        b"hrtimer: tick alive ok",
        b"hrtimer: settime allowed ok",
        b"hrtimer: mono immune ok",
        b"hrtimer: settime cap denied ok",
        b"hrtimer: shell cap preserved ok",
    ):
        assert marker in out, f"missing {marker!r} in:\n{out.decode('utf-8', 'replace')}"

    m_sub = re.search(rb"hrtimer: subtick min=(\d+)us max=(\d+)us hits=(\d+) ok", out)
    assert m_sub, f"sub-tick relative sleep failed:\n{out.decode('utf-8', 'replace')}"
    min_us = int(m_sub.group(1))
    assert 2000 <= min_us < 10000, f"expected 2000 <= min_us < 10000, got {min_us}"

    m_abs = re.search(rb"hrtimer: abstime dt=(\d+)us ok", out)
    assert m_abs, f"TIMER_ABSTIME sleep failed:\n{out.decode('utf-8', 'replace')}"
    abs_us = int(m_abs.group(1))
    assert 3000 <= abs_us < 10000, f"expected 3000 <= abs_us < 10000, got {abs_us}"

    assert b"FAIL" not in out and b"STALLED" not in out and b"LOST" not in out, (
        f"hrtimerdemo reported failure:\n{out.decode('utf-8', 'replace')}"
    )
