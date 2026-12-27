<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 Julian Chu -->

# VM0 IPC authorization

User channel and connection handles are opaque positive integers. Never infer a slot from the value. The kernel allocates fresh handles until the signed integer range is exhausted, then rejects new allocations. The message layout and syscall numbers are unchanged.

| Operation | Allowed | Denied | State after rejection |
|---|---|---|---|
| Create a channel | Calling process with a free slot | No process or capacity | No channel published |
| Bind or remove a name | Channel owner | Other processes, duplicate bind | Original binding retained |
| Open by name | Any process for a user channel or public IPC demo | Private kernel service or missing name | No reference acquired |
| Receive or destroy | Creator process, including its threads | Other processes including fork children | Queue and waiters unchanged |
| Send or pulse | Current holder of a live connection | Detached, foreign or stale handle, reserved unblock pulse | No request queued |
| Read or reply | Receiving task with the current receipt | Other task, consumed or obsolete receipt | Request and reply unchanged |
| Detach | Each holder once, including after server shutdown | Non-holder | Reference count unchanged |
| File I/O and close | Kernel proxy with a live open file obtained through the FD table | Raw user IPC to a private service | File references and service queue unchanged |

Fork delegates one connection reference per held handle. Detach and process exit release that process's references. FD duplication and inheritance continue to use the open-file table. Destroy removes names and invalidates existing connections by channel generation. Pending user-server calls finish with ESRCH. A timed-out received call retains its receipt for cancellation cleanup. Kernel file requests must drain before destruction.

Gate 30 exercises fork, independent detach, owner-only operations, reserved pulses and restart. Gate 29 covers the public IPC demos, timeout and long reads. These checks do not establish cross-core thread-group exit safety.
