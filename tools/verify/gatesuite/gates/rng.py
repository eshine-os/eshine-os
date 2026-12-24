# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Check the VM0 initial stack across consecutive execs."""

from .. import recipes
from ..registry import gate


@gate("58.rtos.at_random_varies", "two execs have distinct nonzero 16-byte AT_RANDOM values",
      fixture="vm0", timeout_s=180.0)
def gate_at_random_varies(ctx):
    start = recipes.shell_line(ctx.s, "rttest atrandom", approve=True)
    ctx.s.expect("AT_RANDOM: two execs nonzero and distinct", 120.0, start=start)
