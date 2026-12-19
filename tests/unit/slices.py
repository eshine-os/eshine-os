# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Expose unmodified file-local definitions to the host with source locations."""
from pathlib import Path


def take(path, *starts):
    lines = Path(path).read_text().splitlines()
    for prefix in starts:
        # Require unique signatures and top-level closing braces. Fail on drift.
        i, = (n for n, line in enumerate(lines) if line.startswith(prefix))
        print(f'#line {i + 1} "{path}"')
        if prefix.startswith('#define ') or lines[i].endswith(';'):
            print(lines[i])
            continue
        for line in lines[i:]:
            print(line)
            if line in ('}', '};'):
                break
        else:
            raise ValueError(prefix)


# REUSE-IgnoreStart
print('/* SPDX-' 'License-Identifier: GPL-2.0-only */')
print('/* Copy' 'right (c) 2026 Julian Chu */')
# REUSE-IgnoreEnd
take('common/eshine_log_core.c', '#define ES_RING_SIZE ', 'static char         g_ring[',
     'static unsigned int g_ring_head;', 'static unsigned int g_ring_len;',
     'static unsigned int g_ring_total;', 'void eshine_log_ring_raw(', 'unsigned int eshine_log_ring_delta(')
take('hypervisor/arch/arm64/mm/stage2.c', '#define PG_4K ', 'static bool guest_range(')
take('hypervisor/kernel/sched.c', 'struct vm_frt {', 'static void frt_sync_frame_locked(')
take('rtos/rt_timer.c', 'struct rt_hrtimer_cpu {', 'static void heap_swap(',
     'static void heap_sift_up(', 'static void heap_sift_down(', 'static int heap_push_locked(',
     'static void heap_remove_locked(', 'static struct rt_hrtimer *heap_pop_locked(',
     'static void heap_rebuild_locked(')
take('rtos/rt_fsrv.c', 'static u32 rf_hex8(')
print('static struct vm_frt vm_frt[1];')
take('hypervisor/kernel/sched.c', 'static bool frt_account_cpu(')
