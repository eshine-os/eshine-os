# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Manifest-driven supervision on VM0."""

import sys

from .. import recipes
from ..registry import gate


@gate("63.obs.ham_policy_tree", "HAM deadlines, abnormal exit, restart budget and capabilities",
      fixture="vm0boot", isolated=True, timeout_s=180.0)
def gate_ham_policy_tree(ctx):
    s = ctx.s
    fail_if = b"pm: stdio bind failed"
    try:
        recipes.vm0_ready(s, ctx.env)
        start = recipes.shell_line(s, "rttest hamprobe", approve=True)
        s.expect("svc: governed", 60.0, start=start)
    except Exception as exc:
        if fail_if in s.buf:
            if hasattr(exc, "add_note"):
                exc.add_note(fail_if.decode())
            # Runner summaries use str(exc), which excludes exception notes.
            print(fail_if.decode(), file=sys.stderr)
        raise
    if fail_if in s.buf:
        raise AssertionError(fail_if.decode())
    output = bytes(s.buf[start:])
    for needle, count in (
        (b"ham: restricted child ok", 2),
        (b"ham: probe missed -> log", 2),
        (b"ham: probe timeout -> log", 2),
        (b"ham: probe error -> restart", 1),
        (b"svc: probe restart", 1),
        (b"ham: probe error -> trip", 1),
        (b"svc: probe giving up", 1),
    ):
        if output.count(needle) != count:
            raise AssertionError(f"expected {count} occurrences of {needle!r}")
