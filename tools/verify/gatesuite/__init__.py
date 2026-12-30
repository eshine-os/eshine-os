# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu

"""Fixture-based gate suite for eshine-os.

This package runs each gate against its own fixture (a fresh QEMU session,
a shared-boot batch, or a static host check), with explicitly named scenario
fixtures for inherently stateful families. Gates use stable numbered
subsystem-prefixed identifiers (<NN>.<subsystem>.<name>).
"""

if not __debug__:
    raise SystemExit("gate suite requires Python assertions enabled")
