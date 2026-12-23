# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""VM0 EL0 userland gates."""

from __future__ import annotations

from ..registry import gate


def _line(ctx, text: str) -> int:
    """Send one shell line; return the mark that anchors its output."""
    data = text if text.endswith("\n") else text + "\n"
    p = ctx.mark()
    if len(data) > 16:
        ctx.s.send_guest(data)
    else:
        ctx.s.send(data)
    return p


@gate("25.user.syscall_basic", "utest EL0 syscall face, uname utsname fields, and calltrace FP walk",
      fixture="vm0", timeout_s=180.0)
def gate_user_syscall_basic(ctx):
    s = ctx.s
    p = _line(ctx, "utest")
    s.expect("utest: pid=", 30.0, start=p)
    s.expect("EL0 syscall OK", 30.0, start=p)

    p = _line(ctx, "unamedemo")
    s.expect("uname: eshine-os 27.04 aarch64 ok", 45.0, start=p)

    p = _line(ctx, "calltrace")
    s.expect("calltrace:", 45.0, start=p)
    s.expect("frames=", 30.0, start=p)


@gate("26.user.proc_lifecycle", "forkdemo reap/exit42, exedemo frame rewrite, pgiddemo setsid/pgid",
      fixture="vm0", timeout_s=200.0)
def gate_user_proc_lifecycle(ctx):
    s = ctx.s
    p = _line(ctx, "forkdemo")
    s.expect("fork: child alive", 45.0, start=p)
    s.expect("fork: reaped pid=", 45.0, start=p)
    s.expect("code=42", 30.0, start=p)

    p = _line(ctx, "exedemo")
    s.expect("exec: phase2 entered arg=42", 45.0, start=p)
    s.expect("rtos> ", 30.0, start=p)

    p = _line(ctx, "pgiddemo")
    s.expect("pgid: child inherits group ok", 45.0, start=p)
    s.expect("pgid: setsid self-leader ok", 30.0, start=p)


@gate("27.user.mmap", "mmapdemo: demand paging (VMA lazy zero-fill + rw + munmap)",
      fixture="vm0", timeout_s=140.0)
def gate_user_mmap(ctx):
    s = ctx.s
    p = _line(ctx, "mmapdemo")
    s.expect("mmap: lazy zero+rw ok", 45.0, start=p)
    s.expect("mmapdemo: unmapped", 30.0, start=p)
    s.expect("rtos> ", 30.0, start=p)


@gate("28.user.musl_pthread", "musl hello loader + 4-thread pthread join via clone(220) TLS/CLEAR_TID",
      fixture="vm0", timeout_s=300.0)
def gate_user_musl_pthread(ctx):
    s = ctx.s
    p = _line(ctx, "run /bin/hello")
    s.expect("musl: hello from /bin/hello", 120.0, start=p)
    s.expect("musl: fmt proof 6*7=42", 30.0, start=p)
    s.expect("run: exited code=0", 60.0, start=p)

    p = _line(ctx, "run /bin/pt")
    s.expect("pthread: 4 threads joined, counter=10 (want 10)", 180.0, start=p)
    s.expect("pthread: self=", 60.0, start=p)
    s.expect("run: exited code=0", 60.0, start=p)


@gate("29.user.ipc_msg", "ipcdemo 3-phase + PI, abortdemo timeout+UNBLOCK pulse, longdemo 1024B MsgRead",
      fixture="vm0", weight=2, timeout_s=300.0)
def gate_user_ipc_msg(ctx):
    s = ctx.s
    p = _line(ctx, "ipcdemo")
    s.expect("ipcdemo: reply 42", 120.0, start=p)
    s.expect("dt=", 30.0, start=p)
    s.expect("rtos> ", 30.0, start=p)

    p = _line(ctx, "abortdemo")
    s.expect("abortdemo: send timed out (-110)", 120.0, start=p)
    s.expect("abort: unblock pulse value=0x", 60.0, start=p)

    p = _line(ctx, "longdemo")
    s.expect("long: 1024B via long slot ok", 45.0, start=p)
    s.expect("long: msg_read mirror ok", 30.0, start=p)
    s.expect("longdemo: reply 42 ok", 45.0, start=p)


@gate("30.user.ipc_pulse_shm", "pulsedemo 5 drained, shmdemo fork-shared VA, msgseg 1024B single-copy",
      fixture="vm0", timeout_s=260.0)
def gate_user_ipc_pulse_shm(ctx):
    s = ctx.s
    p = _line(ctx, "pulsedemo")
    s.expect("pulsedemo: fired 5", 120.0, start=p)
    s.expect("pulse: drained 5 sum=10", 60.0, start=p)

    p = _line(ctx, "shmdemo")
    s.expect("shmdemo: va=0x41000000", 45.0, start=p)
    s.expect("shmdemo: fork shared ok, p2=305419896", 45.0, start=p)
    s.expect("shmdemo: destroyed ok", 30.0, start=p)

    p = _line(ctx, "msgseg")
    s.expect("msgseg: 1024B via window, wire=8B ok", 45.0, start=p)
    s.expect("msgseg: destroyed ok", 30.0, start=p)


@gate("31.user.ipc_mq_pipe_poll", "mqdemo priority 5-3-1, pipedemo EOF, polldemo ppoll timeout/POLLIN/drain",
      fixture="vm0", timeout_s=520.0)
def gate_user_ipc_mq_pipe_poll(ctx):
    s = ctx.s
    p = _line(ctx, "mqdemo")
    s.expect("mqdemo: empty no-wait -110 ok", 45.0, start=p)
    s.expect("mqdemo: order 5 3 1 ok", 45.0, start=p)
    s.expect("mqdemo: unlinked ok", 30.0, start=p)

    p = _line(ctx, "pipedemo")
    s.expect("pipedemo: got 'through the pipe' ok", 45.0, start=p)
    s.expect("pipedemo: eof ok", 30.0, start=p)
    s.expect("pipedemo: closed ok", 30.0, start=p)

    p = _line(ctx, "polldemo")
    s.expect("poll: empty pipe times out ok", 180.0, start=p)
    s.expect("poll: POLLIN after write ok", 120.0, start=p)
    s.expect("poll: drained back to empty ok", 120.0, start=p)
    s.expect("polldemo: done", 60.0, start=p)


@gate("32.user.futex_robust", "futexdemo WAIT/WAKE/timeout + robustdemo exit-path robust list wake",
      fixture="vm0", timeout_s=260.0)
def gate_user_futex_robust(ctx):
    s = ctx.s
    p = _line(ctx, "futexdemo")
    s.expect("futexdemo: mismatch -> -EAGAIN ok", 60.0, start=p)
    s.expect("futexdemo: wake no-waiters -> 0 ok", 30.0, start=p)
    s.expect("futexdemo: poke pair r=0 dt=", 60.0, start=p)
    s.expect("futexdemo: timeout r=-110 dt=", 60.0, start=p)

    p = _line(ctx, "robustdemo")
    s.expect("robust: waiter woke after death ok", 90.0, start=p)


@gate("33.user.signals", "sigdemo ERESTARTSYS, sigqdemo SA_RESTORER/default-term, sigdemo2 altstack/suspend",
      fixture="vm0", weight=2, timeout_s=300.0)
def gate_user_signals(ctx):
    s = ctx.s
    p = _line(ctx, "sigdemo")
    s.expect("sigdemo: child waiting", 45.0, start=p)
    s.expect("sig: handler ran sig=10", 60.0, start=p)
    s.expect("sig: futex restarted -> -EAGAIN ok", 30.0, start=p)
    s.expect("sigdemo: reaped code=7 ok", 45.0, start=p)

    p = _line(ctx, "sigqdemo")
    s.expect("sigq: queued val=48879", 45.0, start=p)
    s.expect("sigq: handler sig=10 val=48879", 45.0, start=p)
    s.expect("sigq: resumed", 30.0, start=p)
    s.expect("sigq: default terminate 140 ok", 45.0, start=p)
    s.expect("sigq: empty poll -11 ok", 30.0, start=p)

    p = _line(ctx, "sigdemo2")
    s.expect("sig2: pending bit ok", 45.0, start=p)
    s.expect("sig2: altstack reg ok", 30.0, start=p)
    s.expect("sig2: handler in own ctx ok", 30.0, start=p)
    s.expect("sig2: resumed -EINTR ok", 30.0, start=p)


@gate("34.user.timers", "timerdemo POSIX timer/itimer + scheddemo setscheduler/rr_get_interval",
      fixture="vm0", weight=2, timeout_s=260.0)
def gate_user_timers(ctx):
    s = ctx.s
    p = _line(ctx, "timerdemo")
    s.expect("timer: periodic fired ok", 90.0, start=p)
    s.expect("timer: delete ok", 30.0, start=p)
    s.expect("itimer: fired ok", 75.0, start=p)

    p = _line(ctx, "scheddemo")
    s.expect("sched: set+get prio 7 ok", 45.0, start=p)
    s.expect("sched: rr slice 40ms ok", 30.0, start=p)


@gate("35.user.vfs_fd", "fddemo resmgr triple, cloexecdemo F_SETFD/F_GETFD, rlimitdemo EMFILE",
      fixture="vm0", timeout_s=240.0)
def gate_user_vfs_fd(ctx):
    s = ctx.s
    p = _line(ctx, "fddemo")
    s.expect("fddemo: via fd tty", 60.0, start=p)
    s.expect("fd=channel triple live", 30.0, start=p)
    s.expect("fddemo: motd 67 bytes", 30.0, start=p)
    s.expect("fddemo: version 5 bytes", 30.0, start=p)

    p = _line(ctx, "cloexecdemo")
    s.expect("cloexec: fd clean ok", 45.0, start=p)
    s.expect("cloexec: bit roundtrip ok", 30.0, start=p)
    s.expect("cloexec: parent fd survives ok", 30.0, start=p)

    p = _line(ctx, "rlimitdemo")
    s.expect("rlimit: 4th open -EMFILE ok", 45.0, start=p)
    s.expect("rlimitdemo: done", 30.0, start=p)


@gate("36.user.fs_storage", "wrdemo ramfs COW/SEEK_END/unlink, lsdemo readdir, fblkdemo virtio-blk RMW",
      fixture="vm0", timeout_s=240.0)
def gate_user_fs_storage(ctx):
    s = ctx.s
    p = _line(ctx, "wrdemo")
    s.expect("wrdemo: wrote 9 ok", 45.0, start=p)
    s.expect("wrdemo: append 7 ok", 30.0, start=p)
    s.expect("wrdemo: read 'ESHINE39-APPEND' ok", 30.0, start=p)
    s.expect("wrdemo: eof after END ok", 30.0, start=p)
    s.expect("wrdemo: unlinked, reopen ENOENT ok", 30.0, start=p)

    p = _line(ctx, "lsdemo")
    s.expect("lsdemo: entries ok, /etc/motd in list", 45.0, start=p)

    p = _line(ctx, "fblkdemo")
    s.expect("fblkdemo: sector rw ok", 45.0, start=p)


@gate("37.user.devices", "rngdemo /dev/random+getrandom, clockdemo REAL/MONO, procdemo /proc table",
      fixture="vm0", timeout_s=180.0)
def gate_user_devices(ctx):
    s = ctx.s
    p = _line(ctx, "rngdemo")
    s.expect("rng: two reads differ", 45.0, start=p)
    s.expect("rng: getrandom 32B", 30.0, start=p)

    p = _line(ctx, "clockdemo")
    s.expect("clock: mono advance ok", 45.0, start=p)
    s.expect("clock: wall sec=1793491", 30.0, start=p)

    p = _line(ctx, "procdemo")
    s.expect("shell-seen", 45.0, start=p)


@gate("38.user.cap_uid", "capdemo CAP_VFS, capdemo2 CAP_SPAWN, uiddemo uuid, shell CAP_ALL regression",
      fixture="vm0", timeout_s=240.0)
def gate_user_cap_uid(ctx):
    s = ctx.s
    p = _line(ctx, "capdemo")
    s.expect("cap: vfs dropped, open -EPERM ok", 45.0, start=p)
    s.expect("cap: getdents64 -EPERM ok", 30.0, start=p)
    s.expect("cap: self-inc-out (no add path) ok", 30.0, start=p)
    s.expect("capdemo: done", 30.0, start=p)

    p = _line(ctx, "capdemo2")
    s.expect("cap: spawn dropped, fork -EPERM ok", 45.0, start=p)
    s.expect("capdemo2: done", 30.0, start=p)

    p = _line(ctx, "uiddemo")
    s.expect("uuid: child differs nonzero ok", 45.0, start=p)
    s.expect("uuid: parent nonzero ok", 30.0, start=p)
    s.expect("uiddemo: done", 30.0, start=p)

    p = _line(ctx, "capdemo")
    s.expect("cap: shell CAP_ALL regression ok", 45.0, start=p)
    s.expect("capdemo: done", 30.0, start=p)


@gate("39.user.busybox_init", "inittab sysinit/respawn + busybox echo/cat/ls/date + /proc/{mem,cpu,interrupts}",
      fixture="vm0", artifacts=("elf", "busybox"), weight=2, timeout_s=300.0)
def gate_user_busybox_init(ctx):
    s = ctx.s
    for needle in (b"init: sysinit /bin/initmark",
                   b"init: inittab processed",
                   b"initmark: wrote /tmp/init40"):
        if needle not in s.buf:
            raise AssertionError("inittab sysinit marker missing: %r" % needle)

    p = _line(ctx, "initrespawn")
    s.expect("init: respawn /bin/beat", 45.0, start=p)
    s.expect("respawn beat", 30.0, start=p)
    s.expect("exited code=42", 30.0, start=p)

    p_run = _line(ctx, "run /bin/busybox echo ESHINE40-BB")
    s.expect("\nESHINE40-BB", 120.0, start=p_run)
    s.expect("run: exited code=0", 60.0, start=p_run)

    p_cat = _line(ctx, "run /bin/busybox cat /tmp/init40")
    s.expect("\nESHINE40-INIT", 120.0, start=p_cat)

    p = _line(ctx, "run /bin/busybox ls -1 /etc")
    s.expect("inittab", 120.0, start=p)
    s.expect("motd", 60.0, start=p)

    p = _line(ctx, "run /bin/busybox date -u")
    s.expect("UTC 2026", 120.0, start=p)

    p = _line(ctx, "run /bin/busybox cat /proc/meminfo")
    s.expect("MemTotal:", 120.0, start=p)

    p = _line(ctx, "run /bin/busybox cat /proc/cpuinfo")
    s.expect("processor\t: 0", 120.0, start=p)
    s.expect("processor\t: 1", 60.0, start=p)

    p = _line(ctx, "run /bin/busybox cat /proc/interrupts")
    s.expect(" 27: ", 120.0, start=p)
    s.expect(" 33: ", 60.0, start=p)
    s.expect(" 0: ", 60.0, start=p)


@gate("40.user.bsh", "bsh: one-shot, built-in hint, interactive ash, history, completion, and Ctrl-C",
      fixture="vm0", artifacts=("elf", "busybox"), weight=2, timeout_s=400.0)
def gate_user_bsh(ctx):
    s = ctx.s
    p = _line(ctx, "bsh echo bsh65-ok")
    s.expect("bsh65-ok", 90.0, start=p)
    s.expect("rtos> ", 60.0, start=p)
    p = _line(ctx, "bsh V=eshine-sub; echo $V")
    s.expect("eshine-sub", 90.0, start=p)
    s.expect("rtos> ", 60.0, start=p)
    p = _line(ctx, "bsh selftest")
    s.expect("run: exited code=127", 90.0, start=p)
    s.expect("bsh: use the RTOS prompt for built-ins such as selftest", 30.0, start=p)
    s.expect("rtos> ", 60.0, start=p)
    p = _line(ctx, "bsh")
    s.expect("ash> ", 30.0, start=p)

    def repl(line: str, needle: bytes):
        pr = _line(ctx, line)
        s.expect(needle, 90.0, start=pr)
        # Line editing redraws the prompt before the command runs.
        end = s.buf.index(needle, pr) + len(needle)
        s.expect("ash> ", 30.0, start=end)

    repl("export W=repl-world", b"\n")
    repl("", b"\n")
    repl("echo $W", b"\nrepl-world")
    repl("echo repl66-ok", b"\nrepl66-ok")
    repl("\x1b[A\x1b[A\x1b[B", b"\nrepl66-ok")
    repl("ec\t tab-ok", b"\ntab-ok")
    repl("echo /bi\t", b"\n/bin/")
    repl("/bin/hel\t", b"musl: hello from /bin/hello")
    p = _line(ctx, "ls /")
    s.expect("bin", 90.0, start=p)
    s.expect("etc", 30.0, start=p)
    s.expect("ash> ", 30.0, start=p)
    p = _line(ctx, "sleep 9")
    s.expect("sleep 9", 30.0, start=p)
    after_echo = s.buf.index(b"sleep 9", p) + len(b"sleep 9")
    s.expect("\n", 30.0, start=after_echo)
    s.send(b"\x03")
    s.expect("^C", 30.0, start=p)
    end = s.buf.index(b"^C", p) + 2
    s.expect("ash> ", 30.0, start=end)
    repl("echo $?", b"\n130")
    p = _line(ctx, "exit")
    s.expect("run: exited code=0", 30.0, start=p)
    s.expect("rtos> ", 30.0, start=p)
    p = _line(ctx, "bsh")
    s.expect("ash> ", 30.0, start=p)
    p = ctx.mark()
    s.send(b"\x04")
    s.expect("rtos> ", 30.0, start=p)


@gate("41.user.part_cpu", "apsdemo CPU partition throttle/steal + parts table",
      fixture="vm0", isolated=True, weight=2, timeout_s=1080.0)
def gate_user_part_cpu(ctx):
    s = ctx.s
    p = _line(ctx, "apsdemo")
    s.expect("aps: contend a=", 360.0, start=p)
    s.expect("A-throttled=", 120.0, start=p)
    s.expect("x ok", 60.0, start=p)
    s.expect("aps: solo a=", 270.0, start=p)
    s.expect("A-steals=", 90.0, start=p)
    s.expect("x ok", 60.0, start=p)
    s.expect("cpart demoA budget 20%", 60.0, start=p)

    p = _line(ctx, "parts")
    s.expect("cpart system budget 100%", 90.0, start=p)


@gate("42.user.part_mem", "mprtdemo: memory partition cap (mmap/fork denied, munmap uncharge, exit 0)",
      fixture="vm0", isolated=True, timeout_s=540.0)
def gate_user_part_mem(ctx):
    s = ctx.s
    p = _line(ctx, "mprtdemo")
    s.expect("mprt: mmap 16p ok", 180.0, start=p)
    s.expect("mprt: mmap -12 budget ok", 60.0, start=p)
    s.expect("mprt: fork denied by budget ok", 60.0, start=p)
    s.expect("mprt: mmap after munmap ok", 60.0, start=p)
    s.expect("mprtdemo: reaped code=0 ok", 60.0, start=p)
    s.expect("mpart mpdemo cur 0/16p", 60.0, start=p)
