# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Exercise VM retirement and the retained EL2 record through the shell."""

import struct
import zlib

from .. import recipes
from ..registry import gate


def _recover(ctx):
    s = ctx.s
    p = ctx.mark()
    s.send("vwdg 1\n")
    s.expect("watchdog armed", 30.0, start=p)
    s.expect("vm1: VM_DEAD", 30.0, start=p)
    s.expect("vm1: CREATED", 30.0, start=p)
    s.expect("[vm1] uart irq on", 60.0, start=p)


@gate("60.host.vwdg_timeout_recover", "VM1 watchdog restarts only its owner",
      fixture="dual", isolated=True)
def gate_vwdg_timeout_recover(ctx):
    _recover(ctx)
    p = ctx.mark()
    ctx.s.send("vmls\n")
    for vmid in (0, 1):
        ctx.s.expect(f"[{vmid}] VM_RUNNING", 30.0, start=p)
    ctx.s.send("vwdgstat\n")
    ctx.s.expect("vwdg vm1 disarmed", 30.0, start=p)


@gate("61.host.reboot_reason_crc", "Check retained watchdog reason, count and CRC32",
      fixture="host", isolated=True)
def gate_reboot_reason_crc(ctx):
    recipes.vm1_boot(ctx.s, ctx.env)
    for count in (1, 2):
        _recover(ctx)
        crc = zlib.crc32(struct.pack("<4I", 0x52425431, 1, 3, count))
        p = ctx.mark()
        ctx.s.send("rebootlog\n")
        ctx.s.expect(f"reboot vm1 reason={3:016x} boot_count={count:016x} "
                     f"crc32={crc:016x}", 30.0, start=p)
