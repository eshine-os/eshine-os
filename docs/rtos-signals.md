<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 Julian Chu -->

# VM0 signals and faults

The native VM0 signal ABI accepts numbers 1 through 31. Standard signals coalesce. Signals 24 through 31 use an eight-entry process queue. The following rules describe the native ABI, including the raw status seen by native wait4.

| Disposition | Result |
|---|---|
| Default (0) | A supported signal terminates the receiving task with status 128 + signal number. |
| Ignore (1) | New sends succeed without queueing or waking. Installing ignore clears queued instances for the process and caller. Ignore survives exec. |
| Handler | The kernel saves the interrupted frame, delivers the handler and restores state on sigreturn. SA_SIGINFO uses a checked user stack. Exec resets caught dispositions. |
| SIGKILL (9) | Cannot be caught, ignored, blocked or consumed by timed wait. Takes priority even inside a handler. Status 137. |
| SIGSTOP (19) | Reserved and excluded from masks, actions and timed wait. VM0 has no job-control stop/resume protocol. Sending it or selecting it for a POSIX timer returns ENOSYS. |

Delivery takes place before returning to EL0 following a syscall, a handled exception, an IRQ or a task switch. The process leader handles process-directed signals. A task-directed standard signal targets its own task. A task blocked in the kernel may still need to reach a return point. Fatal delivery requests [group exit](rtos-lifetime.md), including when a nonleader receives the signal. A stalled peer can prevent completion.

Invalid user return addresses and out-of-range user stacks take the fault path with status 139. Hardware fault details remain available for unrecoverable EL0 exceptions. Kernel stack checks and invalid kernel return state still raise kernel diagnostics.

Crash inspection requires full capabilities. The intentional stack overflow test additionally requires the console shell leader executing the matching operator-approved admin test. Gates 16, 33, 34, 38, 46 and 71 cover stack guards, IRQ delivery, timers, diagnostic access, crash records, panic retention and signal frames.
