# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""WP-12 gate: static RT sigqueue, SA_SIGINFO delivery, SA_RESTART, sigreturn hardening."""

from ..registry import gate


def _send(ctx, cmd):
    p = len(ctx.s.buf)
    ctx.s.send(cmd + "\n")
    return p


@gate("71.rtos.siginfo_rt_queue",
      "siginfodemo: RT FIFO no-coalesce, si_value, -EAGAIN full, SA_RESTART/-EINTR, "
      "sigreturn PSTATE/PC/SP sanitization, unwritable-stack termination",
      fixture="vm0", weight=2, timeout_s=300.0)
def gate_rtos_siginfo_rt_queue(ctx):
    p = _send(ctx, "siginfodemo")
    ctx.s.expect("siginfo: all ok", 120.0, start=p)
    ctx.s.expect("rtos> ", 30.0, start=p)
    output = bytes(ctx.s.buf[p:])
    for proof in (
        b"siginfo: fifo 111 222 333 ok",
        b"siginfo: fields signo/code/pid ok",
        b"siginfo: queue full -EAGAIN ok",
        b"siginfo: drain 8 fifo ok",
        b"siginfo: SA_RESTART -EAGAIN ok",
        b"siginfo: no SA_RESTART -EINTR ok",
        b"siginfo: forged pstate sanitized ok",
        b"siginfo: forged pc rejected ok",
        b"siginfo: forged sp rejected ok",
        b"siginfo: gpr restore ok",
        b"siginfo: pc redirect ok",
        b"siginfo: unwritable stack terminated ok",
        b"siginfo: all ok",
    ):
        assert proof in output, f"missing {proof!r}"
    assert b"FAIL" not in output, "unexpected FAIL in siginfodemo output"