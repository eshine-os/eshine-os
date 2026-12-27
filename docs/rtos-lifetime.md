<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 Julian Chu -->

# VM0 thread lifetime and CPU affinity

Raw `exit` (93) ends the calling thread. When the leader exits first,
a remaining member takes over process-directed signal delivery. The original
leader's status is retained until the last member exits. Callers that relied
on leader exit to stop peers must use `exit_group` (94).

Any member can request group exit. A fatal signal, an unrecoverable EL0
fault or a foreground console interrupt also requests group exit. The first
group request accepted under the clone publication lock selects the
coordinator and overrides any saved leader status. The last individual
exit uses the same lock to close publication. Only the coordinator publishes
a zombie. Concurrent waiters can reap each child once. Native exact-PID
wait4 retains its 64-bit raw status. Clone children and wait-any retain
their 32-bit encoded status.

The coordinator pins peer slots before sending stop requests. A parked cooperative frame can be detached under its
queue lock. An interrupted kernel frame must reach a safe point first.
The switch publishes the new current task with release ordering after changing
the stack and TTBR. The coordinator checks both CPUs with acquire loads.

Stack timers stay reachable until cancellation under the owning heap lock.
A running callback must finish before the coordinator can retire its stack.
Process timers count deliveries outside the timer slot lock. The coordinator
checks progress once per tick with a shared budget of RT_HZ ticks (one second
at nominal tick rate). On timeout it reports the phase and pending bitmap,
keeps the process EXITING and retains the pinned slots and address space.
A blocking parent wait remains pending. There is no automatic recovery.

The task's retirement record holds its slot generation and virtual counter
samples for confirmed departure, last sleep callback (zero if absent), timer
drain, final release and first reuse. The next retirement replaces this record.

## Migration and locking

The affinity mask reports the requested CPU. Ready tasks dispatch on their
existing queue. Blocked tasks complete their original wait on wakeup. Running
tasks hand off at EL0 return. The source saves lazy FP state and detaches its
queue token before switching to idle. Only the idle stack publishes the new
owner and queues the saved frame. Queue operations recheck ownership after
locking. No path holds two ready locks together.

Publication precedes the slot lock. Pinning and releasing scan at most
RT_POOL_MAX slots. Wait-object locks precede ready locks. A queue unlink
scans at most RT_NPRIO heads and RT_POOL_MAX entries. Migration adds a
detached source unlink and destination requeue in separate critical sections,
plus at most one FP frame save under the FP lock. Timer callbacks run outside
the heap lock. No group wait holds a queue, slot or timer lock. These are
work bounds, not measured hardware latency limits.

Gate 26 runs the fork demo and checks parent status for remote execution,
timer cancellation, completed expiry, ready and blocked migration, and a
timer racing exit. It also covers leader-first exit, a member requesting
group exit, status precedence and two waiters sharing one child. The race can resolve in either order. The gate does not
force a stuck CPU or prove a hardware deadline.
