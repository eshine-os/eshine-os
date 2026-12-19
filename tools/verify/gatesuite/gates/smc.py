# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Guest SMC filtering and peer liveness."""

from .. import recipes, serial
from ..registry import gate


@gate("57.host.smc_trap_deny", "VM1 SMC allow-list, return PC and peer liveness",
      fixture="host", artifacts=("elf", "linux"), isolated=True, timeout_s=480.0)
def gate_smc_trap_deny(ctx):
    s = ctx.s
    recipes.vm0_ready(s, ctx.env, attach=False)
    recipes.vm2_ready(s, ctx.env)
    recipes.escape_to_host(s)
    recipes.vm1_ready(s, ctx.env)

    p = ctx.mark()
    s.send("smctest\n")
    s.expect("\nvm1> ", 30.0, start=p)
    lines = s.buf[p:].splitlines()
    for case in ("version", "sip", "oem", "unknown", "imm"):
        if lines.count(f"smc {case} OK".encode()) != 1:
            raise AssertionError(f"SMC {case} failed: {s.buf[p:][-400:]!r}")
    serial.token_echo(s, "SMC1")

    for vm, prompt in ((0, "\r\nrtos> "), (2, "~ # ")):
        recipes.escape_to_host(s)
        recipes.attach_vm(s, vm, prompt, wake_retries=6, timeout_s=60.0)
        serial.token_echo(s, f"SMC{vm}")
