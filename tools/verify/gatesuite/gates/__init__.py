# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Gate modules; importing this package registers every gate."""

from . import host           # noqa: F401
from . import rtos           # noqa: F401
from . import dual           # noqa: F401
from . import userland       # noqa: F401
from . import observability  # noqa: F401
from . import linux          # noqa: F401
from . import heavy          # noqa: F401
from . import smc            # noqa: F401
from . import rng            # noqa: F401
from . import frt            # noqa: F401
from . import fault_recover  # noqa: F401
from . import cntp           # noqa: F401
from . import ham_policy     # noqa: F401
from . import vm2_io         # noqa: F401
from . import vgic_overflow  # noqa: F401
from . import hrtimer        # noqa: F401
from . import mmap_futex     # noqa: F401
from . import virtio_ext     # noqa: F401
from . import siginfo        # noqa: F401
from . import full_linux     # noqa: F401
