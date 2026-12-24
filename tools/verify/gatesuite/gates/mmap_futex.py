# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Temporary WP-11 gates for mmap flags/ramfs W^X and futex PI/requeue."""

from .. import recipes
from ..registry import gate


@gate("68.rtos.mmap_flags_wx",
      "mmapflagsdemo: MAP_* flags, MAP_FIXED bounds, ramfs RO map, strict W^X",
      fixture="vm0")
def gate_rtos_mmap_flags_wx(ctx):
    p = recipes.shell_line(ctx.s, "rttest demo mmapflags", approve=True)
    ctx.s.expect("mmapflags: all ok", 60.0, start=p)
    ctx.s.expect("ash> ", 30.0, start=p)
    output = bytes(ctx.s.buf[p:])
    for proof in (
        b"mmapflags: legacy flags=0 ok",
        b"mmapflags: wx and flags reject ok",
        b"mmapflags: private/shared fork ok",
        b"mmapflags: map_fixed bounds+noclub ok",
        b"mmapflags: ramfs ro map+fault ok",
        b"mmapflags: cap_mm enforce ok",
        b"mmapflags: all ok",
    ):
        assert proof in output, f"missing {proof!r}"
    assert b"FAIL" not in output, "unexpected FAIL in mmapflagsdemo output"


@gate("69.rtos.futex_pi_requeue",
      "futexpidemo: FUTEX_LOCK_PI/UNLOCK_PI inheritance, owner-died recovery, FUTEX_REQUEUE",
      fixture="vm0")
def gate_rtos_futex_pi_requeue(ctx):
    p = recipes.shell_line(ctx.s, "rttest demo futexpi", approve=True)
    ctx.s.expect("futexpi: all ok", 60.0, start=p)
    ctx.s.expect("ash> ", 30.0, start=p)
    output = bytes(ctx.s.buf[p:])
    for proof in (
        b"futexpi: uaccess checks ok",
        b"futexpi: basic lock/deadlk/unlock ok",
        b"futexpi: pi boost/timeout/order/restore ok",
        b"futexpi: owner-died robust recovery ok",
        b"futexpi: requeue wake+move ok",
        b"futexpi: all ok",
    ):
        assert proof in output, f"missing {proof!r}"
    assert b"FAIL" not in output, "unexpected FAIL in futexpidemo output"
