<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 Julian Chu -->

# VM0 File Service Message Capacities and Stack Usage

This document records the VM0 file-service IPC capacity contract (`rtos/rtos.h`) after separating inline request payloads from reply payloads. Binary layouts and syscall numbers are unchanged.

## 1. Layout and Byte Capacities

| Symbol | Size / Offset | Purpose |
| --- | --- | --- |
| `RT_FD_DATA` | `44` B | Inline request payload capacity (`data`, `io.bytes`, `path.name`, `rt_fdrename.dst`) |
| `RT_FD_RDATA` | `64` B | Independent IPC reply payload capacity (`rt_msg_reply` source buffer) |
| `struct rt_fdreq` | `60` B (`_Static_assert`) | `u32 op` (4 B) + 12 B union header (`a`/`ocb`/`rsv` etc.) + `44` B inline payload (`io.bytes` and `path.name` at offset `16`) |
| `struct rt_fdrename` | `104` B | `struct rt_fdreq req` (60 B) + `char dst[RT_FD_DATA]` (44 B) |

Length fields (`req.a`, `req.io.count`, return values of `read`/`write`) are measured in bytes.

## 2. Per-Service Capacity, Termination, and Error Contract

| Service | File | Request (`RT_FD_DATA`, 44 B) | Reply (`RT_FD_RDATA`, 64 B) | Empty / Exact-Fit / Over-Limit & Errors |
| --- | --- | --- | --- | --- |
| **RAMFS** | `rtos/fs/rt_ramfs.c`, `rtos/fs/rt_fsrv.c` | Paths (`rf_node.path`, `prefix`, `norm`, `dst_raw`, `dst`) are `char[44]`; writes clamp `n = min(req.a, 44)`. `fd_copy_path` copies at most `43` bytes and NUL-terminates inside the sender/kernel copy; `dst_raw[43] = '\0'` defensively terminates on receive. | Reads clamp `n = min(req.a, 64)` and `n <= nd->size - o->off`; `o->off` advances by the returned `n`. `READDIR` returns `char out[1 + sizeof(rf_nodes[0].path)]` (type byte + NUL-terminated full path, `_Static_assert(sizeof(out) <= RT_FD_RDATA)`). | Empty path returns `-ES_ENOENT`/`-ES_EINVAL` per op; path length `>= 44` (or rename target `dlen + suffix >= 44`) is rejected without truncating silently. Read at/past EOF returns `0` bytes; short read returns actual bytes copied and advances `o->off` by `n`. Directory FD read returns `-ES_EISDIR`; bad OCB returns `-ES_EBADF`; core paths return `-ES_EPERM`; writes past 4096 B return `-ES_ENOMEM`. |
| **Block device (`srv_blkdev`)** | `rtos/drivers/rt_blk.c` | Writes clamp `n = min(req.a, 44)`; checks `o->off >= 64 * 512` or `insec + n > 512` -> `-22` (`EINVAL`). | Reads use stack buffer `char out[RT_FD_RDATA]` (64 B). Rejects `n > sizeof(out)` or `o->off >= 64 * 512` or `insec + n > 512` with `-22` (`EINVAL`); does not silently truncate reads above 64 B. | Invalid OCB returns `-9` (`EBADF`); backend I/O error returns `-5` (`EIO`). Offset `o->off` advances only after successful `rt_blk_rw` and copy-out. |
| **AF_UNIX sockets** | `rtos/net/rt_sock.c` | Bind/connect paths are bounded by `min(RT_SOCK_PATH, RT_FD_DATA)` with NUL termination in the copied buffer. Writes clamp `n = min(req.a, 44)`; if peer ring lacks room (`pe->count + n > SOCK_RX`), returns `-110` (`ETIMEDOUT`) without partial write. | Reads use `char out[RT_FD_RDATA]` (64 B), clamping `n = min(req.a, sk->count, 64)`, popping `n` bytes from `sk->rx` and replying with `n`. | Empty queue returns `0` if peer closed (EOF) or `-110` if peer alive. Bad OCB returns `-9`; invalid state returns `-22`; dead peer on write returns `-32`. |
| **UDP** | `rtos/net/rt_udp.c` | Outbound payload requires `req->a <= RT_FD_DATA` (44 B); inbound frame check enforces `udp_len <= UDP_HEADER + RT_FD_DATA`. | Reply uses `struct rt_udp_packet` sized for the datagram payload within `RT_FD_RDATA` via `rt_fsrv.c` clamp. | Missing destination port or `req->a > 44` is rejected without transmitting. |
| **procfs** | `rtos/fs/rt_procfs.c` | Requests carry `req.io.count` and OCB/handle fields. | Reads clamp `cap = min(req.io.count, 64)` into `char out[RT_FD_RDATA]`. Task name copy reserves slot for NUL terminator (`for (i = 1; i < RT_FD_RDATA && t->name[i - 1]; i++)`). | Short reads advance offset by returned bytes; EOF returns `0`. |

NUL-terminator ownership:
- **Request path strings**: the caller/kernel proxy (`rt_fsrv.c`, `rt_sock.c`) reserves the final byte for `'\0'`, and the server defensively ensures termination before lookup.
- **Directory reply records**: RAMFS owns the type byte at `out[0]` and the NUL terminator within `out[1..sizeof(out)-1]`; `rt_fsrv.c` reads into `char kname[RT_FD_RDATA]`.
- **Byte streams (`read`/`write` on files, block device, sockets, UDP)**: binary byte buffers with explicit length `n`; no trailing NUL is appended or stripped.

## 3. `srv_blkdev` Stack Frame Change

Separating reply capacity from `rt_fdreq` introduced `char out[RT_FD_RDATA]` (`64` B) inside `RT_FDOP_READ` of `srv_blkdev` (`rtos/drivers/rt_blk.c`). This accounts directly for the `srv_blkdev` static stack frame growing from `160` B to `224` B (`+64` B), with no dynamic stack allocation.

## 4. Gate Coverage and Open Boundary Items

- Covered in `4c` verification logs (`.work/c1a/logs/result`): Gate `36` and Gate `49` (AF_UNIX sockets, path/data I/O).
- **Pending manual verification / approval**:
  - Dedicated boundary tests for exact `44` B / `45` B request writes, exact `64` B / `65` B `srv_blkdev` reads (verifying `-22`), and `READDIR` entries at maximum `rf_nodes[0].path` length (`43` chars + NUL + type byte = `45` B `<= 64` B).
  - Re-archiving `.work/c1a/logs/{base,final}.su` on the final candidate if `srv_blkdev` or `RT_FD_RDATA` changes.
