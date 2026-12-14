#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Fixture-based gate suite entry point.

Gates run in independent fixtures (a fresh QEMU per gate, a shared-boot
batch, or one scenario fixture for stateful families).  Gates use numbered
subsystem identifiers (`<NN>.<subsystem>.<name>`).

Examples:
    python3 tools/verify/gate_suite.py --suite smoke
    python3 tools/verify/gate_suite.py --suite green --retries 2
    python3 tools/verify/gate_suite.py --gates 02.host.mmu,1-5,rtos.*,net
    python3 tools/verify/gate_suite.py --list
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from gatesuite.cli import main  # noqa: E402

if __name__ == "__main__":
    sys.exit(main())
