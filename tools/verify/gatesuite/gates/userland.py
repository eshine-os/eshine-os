# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""VM0 EL0 userland gates."""

from __future__ import annotations

from .. import recipes
from ..registry import gate


@gate("25.user.syscall_basic", "utest EL0 syscall face, uname utsname fields, and calltrace FP walk",
      fixture="vm0", timeout_s=180.0)
def gate_user_syscall_basic(ctx):
    s = ctx.s
    p = recipes.shell_line(ctx.s, "rttest utest", approve=True)
    s.expect("utest: pid=", 30.0, start=p)
    s.expect("EL0 syscall OK", 30.0, start=p)

    p = recipes.shell_line(ctx.s, "rttest demo uname", approve=True)
    rel = ctx.env.version.split("-")[0]
    s.expect(f"uname: eshine-os {rel} aarch64 ok", 45.0, start=p)

    p = recipes.shell_line(ctx.s, "rtctl calltrace")
    s.expect("calltrace:", 45.0, start=p)
    s.expect("frames=", 30.0, start=p)


@gate("26.user.proc_lifecycle", "forkdemo reap/exit42, exedemo frame rewrite, pgiddemo setsid/pgid",
      fixture="vm0", timeout_s=200.0)
def gate_user_proc_lifecycle(ctx):
    s = ctx.s
    p = recipes.shell_line(ctx.s, "rttest demo fork", approve=True)
    s.expect("fork: child alive", 45.0, start=p)
    s.expect("fork: reaped pid=", 45.0, start=p)
    s.expect("code=42", 30.0, start=p)
    s.expect("group: remote cancel expiry ready blocked race ok", 30.0, start=p)
    s.expect("scope: member leader last wait ok", 30.0, start=p)

    p = recipes.shell_line(ctx.s, "rttest demo exe", approve=True)
    s.expect("exec: phase2 entered arg=42", 45.0, start=p)
    s.expect("ash> ", 30.0, start=p)

    p = recipes.shell_line(ctx.s, "rttest demo pgid", approve=True)
    s.expect("pgid: child inherits group ok", 45.0, start=p)
    s.expect("pgid: setsid self-leader ok", 30.0, start=p)


@gate("27.user.mmap", "mmapdemo: demand paging (VMA lazy zero-fill + rw + munmap)",
      fixture="vm0", timeout_s=140.0)
def gate_user_mmap(ctx):
    s = ctx.s
    p = recipes.shell_line(ctx.s, "rttest demo mmap", approve=True)
    s.expect("mmap: lazy zero+rw ok", 45.0, start=p)
    s.expect("mmapdemo: unmapped", 30.0, start=p)
    s.expect("ash> ", 30.0, start=p)


@gate("28.user.musl_pthread", "musl hello loader + 4-thread pthread join via clone(220) TLS/CLEAR_TID",
      fixture="vm0", timeout_s=300.0)
def gate_user_musl_pthread(ctx):
    s = ctx.s
    p = recipes.shell_line(ctx.s, "/bin/hello; echo status=$?")
    s.expect("musl: hello from /bin/hello", 120.0, start=p)
    s.expect("musl: fmt proof 6*7=42", 30.0, start=p)
    s.expect("\nstatus=0\r\n", 60.0, start=p)

    p = recipes.shell_line(ctx.s, "/bin/pt; echo status=$?")
    s.expect("pthread: 4 threads joined, counter=10 (want 10)", 180.0, start=p)
    s.expect("pthread: self=", 60.0, start=p)
    s.expect("fork quota: one winner, reap restores slot", 30.0, start=p)
    s.expect("nice: 40 round trips OK", 30.0, start=p)
    s.expect("\nstatus=0\r\n", 60.0, start=p)


@gate("29.user.ipc_msg", "ipcdemo 3-phase + PI, abortdemo timeout+UNBLOCK pulse, longdemo 1024B MsgRead",
      fixture="vm0", weight=2, timeout_s=300.0)
def gate_user_ipc_msg(ctx):
    s = ctx.s
    p = recipes.shell_line(ctx.s, "rttest demo ipc", approve=True)
    s.expect("ipcdemo: reply 42", 120.0, start=p)
    s.expect("dt=", 30.0, start=p)
    s.expect("ash> ", 30.0, start=p)

    p = recipes.shell_line(ctx.s, "rttest demo abort", approve=True)
    s.expect("abortdemo: send timed out (-110)", 120.0, start=p)
    s.expect("abort: unblock pulse value=0x", 60.0, start=p)

    p = recipes.shell_line(ctx.s, "rttest demo long", approve=True)
    s.expect("long: 1024B via long slot ok", 45.0, start=p)
    s.expect("long: msg_read mirror ok", 30.0, start=p)
    s.expect("longdemo: reply 42 ok", 45.0, start=p)


@gate("30.user.ipc_pulse_shm", "pulsedemo 5 drained, shmdemo fork-shared VA, msgseg 1024B single-copy",
      fixture="vm0", timeout_s=260.0)
def gate_user_ipc_pulse_shm(ctx):
    s = ctx.s
    p = recipes.shell_line(ctx.s, "rttest demo pulse", approve=True)
    s.expect("pulsedemo: fired 5", 120.0, start=p)
    s.expect("pulse: drained 5 sum=10", 60.0, start=p)

    p = recipes.shell_line(ctx.s, "rttest demo shm", approve=True)
    s.expect("shmdemo: va=0x41000000", 45.0, start=p)
    s.expect("shmdemo: fork shared ok, p2=305419896", 45.0, start=p)
    s.expect("shmdemo: destroyed ok", 30.0, start=p)

    p = recipes.shell_line(ctx.s, "rttest demo msgseg", approve=True)
    s.expect("msgseg: 1024B via window, wire=8B ok", 45.0, start=p)
    s.expect("msgseg: destroyed ok", 30.0, start=p)
    s.expect("msgseg: ownership and restart ok", 30.0, start=p)


@gate("31.user.ipc_mq_pipe_poll", "mqdemo priority 5-3-1, pipedemo EOF, polldemo ppoll timeout/POLLIN/drain",
      fixture="vm0", timeout_s=520.0)
def gate_user_ipc_mq_pipe_poll(ctx):
    s = ctx.s
    p = recipes.shell_line(ctx.s, "rttest demo mq", approve=True)
    s.expect("mqdemo: empty no-wait -110 ok", 45.0, start=p)
    s.expect("mqdemo: order 5 3 1 ok", 45.0, start=p)
    s.expect("mqdemo: unlinked ok", 30.0, start=p)

    p = recipes.shell_line(ctx.s, "rttest demo pipe", approve=True)
    s.expect("pipedemo: got 'through the pipe' ok", 45.0, start=p)
    s.expect("pipedemo: eof ok", 30.0, start=p)
    s.expect("pipedemo: closed ok", 30.0, start=p)

    p = recipes.shell_line(ctx.s, "rttest demo poll", approve=True)
    s.expect("poll: empty pipe times out ok", 180.0, start=p)
    s.expect("poll: POLLIN after write ok", 120.0, start=p)
    s.expect("poll: drained back to empty ok", 120.0, start=p)
    s.expect("polldemo: done", 60.0, start=p)


@gate("32.user.futex_robust", "futexdemo WAIT/WAKE/timeout + robustdemo exit-path robust list wake",
      fixture="vm0", timeout_s=260.0)
def gate_user_futex_robust(ctx):
    s = ctx.s
    p = recipes.shell_line(ctx.s, "rttest demo futex", approve=True)
    s.expect("futexdemo: mismatch -> -EAGAIN ok", 60.0, start=p)
    s.expect("futexdemo: wake no-waiters -> 0 ok", 30.0, start=p)
    s.expect("futexdemo: poke pair r=0 dt=", 60.0, start=p)
    s.expect("futexdemo: timeout r=-110 dt=", 60.0, start=p)

    p = recipes.shell_line(ctx.s, "rttest demo robust", approve=True)
    s.expect("robust: waiter woke after death ok", 90.0, start=p)


@gate("33.user.signals", "sigdemo ERESTARTSYS, sigqdemo SA_RESTORER/default-term, sigdemo2 altstack/suspend",
      fixture="vm0", weight=2, timeout_s=300.0)
def gate_user_signals(ctx):
    s = ctx.s
    p = recipes.shell_line(ctx.s, "rttest demo sig", approve=True)
    s.expect("sigdemo: child waiting", 45.0, start=p)
    s.expect("sig: handler ran sig=10", 60.0, start=p)
    s.expect("sig: futex restarted -> -EAGAIN ok", 30.0, start=p)
    s.expect("sigdemo: reaped code=7 ok", 45.0, start=p)
    s.expect("sig: ignored signal and IRQ kill 137 ok", 45.0, start=p)
    p = recipes.shell_line(ctx.s, "rtctl crashinfo", approve=True)
    s.expect(" code 137 tick ", 45.0, start=p)

    p = recipes.shell_line(ctx.s, "rttest demo sigq", approve=True)
    s.expect("sigq: queued val=48879", 45.0, start=p)
    s.expect("sigq: handler sig=10 val=48879", 45.0, start=p)
    s.expect("sigq: resumed", 30.0, start=p)
    s.expect("sigq: default terminate 140 ok", 45.0, start=p)
    s.expect("sigq: empty poll -11 ok", 30.0, start=p)

    p = recipes.shell_line(ctx.s, "rttest demo sig2", approve=True)
    s.expect("sig2: pending bit ok", 45.0, start=p)
    s.expect("sig2: altstack reg ok", 30.0, start=p)
    s.expect("sig2: handler in own ctx ok", 30.0, start=p)
    s.expect("sig2: resumed -EINTR ok", 30.0, start=p)


@gate("34.user.timers", "timerdemo POSIX timer/itimer + scheddemo setscheduler/rr_get_interval",
      fixture="vm0", weight=2, timeout_s=260.0)
def gate_user_timers(ctx):
    s = ctx.s
    p = recipes.shell_line(ctx.s, "rttest demo timer", approve=True)
    s.expect("timer: periodic fired ok", 90.0, start=p)
    s.expect("timer: delete ok", 30.0, start=p)
    s.expect("itimer: fired ok", 75.0, start=p)

    p = recipes.shell_line(ctx.s, "rttest demo sched", approve=True)
    s.expect("sched: set+get prio 7 ok", 45.0, start=p)
    s.expect("sched: rr slice 40ms ok", 30.0, start=p)


@gate("35.user.vfs_fd", "fddemo resmgr triple, cloexecdemo F_SETFD/F_GETFD, rlimitdemo EMFILE",
      fixture="vm0", timeout_s=240.0)
def gate_user_vfs_fd(ctx):
    s = ctx.s
    p = recipes.shell_line(ctx.s, "rttest demo fd", approve=True)
    s.expect("fddemo: via fd tty", 60.0, start=p)
    s.expect("fd=channel triple live", 30.0, start=p)
    s.expect("fddemo: motd 67 bytes", 30.0, start=p)
    # /etc/version is a fixed five-byte I/O fixture, independent of VERSION.
    s.expect("fddemo: version 5 bytes", 30.0, start=p)

    p = recipes.shell_line(ctx.s, "rttest demo cloexec", approve=True)
    s.expect("cloexec: fd clean ok", 45.0, start=p)
    s.expect("cloexec: bit roundtrip ok", 30.0, start=p)
    s.expect("cloexec: parent fd survives ok", 30.0, start=p)

    p = recipes.shell_line(ctx.s, "rttest demo rlimit", approve=True)
    s.expect("rlimit: 4th open -EMFILE ok", 45.0, start=p)
    s.expect("rlimitdemo: done", 30.0, start=p)


@gate("36.user.fs_storage", "wrdemo ramfs COW/SEEK_END/unlink, lsdemo readdir, fblkdemo virtio-blk RMW",
      fixture="vm0", timeout_s=240.0)
def gate_user_fs_storage(ctx):
    s = ctx.s
    p = recipes.shell_line(ctx.s, "rttest demo wr", approve=True)
    s.expect("wrdemo: wrote 9 ok", 45.0, start=p)
    s.expect("wrdemo: append 7 ok", 30.0, start=p)
    s.expect("wrdemo: read 'ESHINE39-APPEND' ok", 30.0, start=p)
    s.expect("wrdemo: eof after END ok", 30.0, start=p)
    s.expect("wrdemo: unlinked, reopen ENOENT ok", 30.0, start=p)
    s.expect("wrdemo: identity ok", 30.0, start=p)

    p = recipes.shell_line(ctx.s, "rttest demo ls", approve=True)
    s.expect("lsdemo: bounds ok", 45.0, start=p)
    s.expect("lsdemo: entries ok, /etc/motd in list", 45.0, start=p)

    p = recipes.shell_line(ctx.s, "rttest demo fblk", approve=True)
    s.expect("fblkdemo: bounds ok", 45.0, start=p)
    s.expect("socket: bounds ok", 45.0, start=p)
    s.expect("fblkdemo: sector rw ok", 45.0, start=p)


@gate("37.user.devices", "rngdemo /dev/random+getrandom, clockdemo REAL/MONO, procdemo /proc table",
      fixture="vm0", timeout_s=180.0)
def gate_user_devices(ctx):
    s = ctx.s
    p = recipes.shell_line(ctx.s, "rttest demo rng", approve=True)
    s.expect("rng: two reads differ", 45.0, start=p)
    s.expect("rng: getrandom 32B", 30.0, start=p)

    p = recipes.shell_line(ctx.s, "rttest demo clock", approve=True)
    s.expect("clock: mono advance ok", 45.0, start=p)
    s.expect("clock: wall sec=1793491", 30.0, start=p)

    p = recipes.shell_line(ctx.s, "rttest demo proc", approve=True)
    s.expect("shell-seen", 45.0, start=p)


@gate("38.user.cap_uid", "capdemo CAP_VFS, capdemo2 CAP_SPAWN, uiddemo uuid, shell CAP_ALL regression",
      fixture="vm0", timeout_s=240.0)
def gate_user_cap_uid(ctx):
    s = ctx.s
    p = recipes.shell_line(ctx.s, "rttest demo cap", approve=True)
    s.expect("cap: diagnostics denied ok", 45.0, start=p)
    s.expect("cap: vfs dropped, open -EPERM ok", 45.0, start=p)
    s.expect("cap: getdents64 -EPERM ok", 30.0, start=p)
    s.expect("cap: self-inc-out (no add path) ok", 30.0, start=p)
    s.expect("capdemo: done", 30.0, start=p)

    p = recipes.shell_line(ctx.s, "rttest demo cap2", approve=True)
    s.expect("cap: spawn dropped, fork -EPERM ok", 45.0, start=p)
    s.expect("capdemo2: done", 30.0, start=p)

    p = recipes.shell_line(ctx.s, "rttest demo uid", approve=True)
    s.expect("uuid: child differs nonzero ok", 45.0, start=p)
    s.expect("uuid: parent nonzero ok", 30.0, start=p)
    s.expect("uiddemo: done", 30.0, start=p)

    p = recipes.shell_line(ctx.s, "rttest demo cap", approve=True)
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

    p = recipes.shell_line(ctx.s, "rttest initrespawn", approve=True)
    s.expect("init: respawn /bin/beat", 45.0, start=p)
    s.expect("respawn beat", 30.0, start=p)
    s.expect("exited code=42", 30.0, start=p)

    p_run = recipes.shell_line(ctx.s, "/bin/busybox echo ESHINE40-BB; echo status=$?")
    s.expect("\nESHINE40-BB", 120.0, start=p_run)
    s.expect("\nstatus=0\r\n", 60.0, start=p_run)

    p_cat = recipes.shell_line(ctx.s, "/bin/busybox cat /tmp/init40")
    s.expect("\nESHINE40-INIT", 120.0, start=p_cat)

    p = recipes.shell_line(ctx.s, "/bin/busybox ls -1 /etc")
    s.expect("inittab", 120.0, start=p)
    s.expect("motd", 60.0, start=p)

    p = recipes.shell_line(ctx.s, "/bin/busybox date -u")
    s.expect("UTC 2026", 120.0, start=p)

    p = recipes.shell_line(ctx.s, "/bin/busybox cat /proc/meminfo")
    s.expect("MemTotal:", 120.0, start=p)

    p = recipes.shell_line(ctx.s, "/bin/busybox cat /proc/cpuinfo")
    s.expect("processor\t: 0", 120.0, start=p)
    s.expect("processor\t: 1", 60.0, start=p)

    p = recipes.shell_line(ctx.s, "/bin/busybox cat /proc/interrupts")
    s.expect(" 27: ", 120.0, start=p)
    s.expect(" 33: ", 60.0, start=p)
    s.expect(" 0: ", 60.0, start=p)


@gate("40.user.bsh", "default ash: one-shot, history, completion, cwd/fs ops, redir/pipe, Ctrl-C and session restart",
      fixture="vm0", artifacts=("elf", "busybox"), weight=2, timeout_s=480.0)
def gate_user_bsh(ctx):
    s = ctx.s
    p = recipes.shell_line(s, "/bin/busybox sh -c 'echo bsh65-ok'")
    s.expect("\nbsh65-ok", 90.0, start=p)
    s.expect("ash> ", 60.0, start=p)
    p = recipes.shell_line(s, "/bin/busybox sh -c 'V=eshine-sub; echo $V'")
    s.expect("\neshine-sub", 90.0, start=p)
    s.expect("ash> ", 60.0, start=p)
    p = recipes.shell_line(s, "/bin/busybox sh -c selftest; echo status=$?")
    s.expect("\nstatus=127\r\n", 90.0, start=p)
    s.expect("ash> ", 60.0, start=p)
    p = recipes.shell_line(s, "rttest selftest")
    s.expect("selftest OK", 30.0, start=p)
    s.expect("ash> ", 30.0, start=p)

    def repl(line: str, needle: bytes):
        pr = recipes.shell_line(ctx.s, line)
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
    p = recipes.shell_line(ctx.s, "ls /")
    s.expect("bin", 90.0, start=p)
    s.expect("etc", 30.0, start=p)
    s.expect("ash> ", 30.0, start=p)
    repl("pwd", b"\n/")
    repl("cd /bin && pwd", b"\n/bin")
    repl("ls", b"hello")
    repl("./hello", b"musl: hello from /bin/hello")
    repl("cd .. && pwd", b"\n/")
    repl("cd /etc && cat motd", b"eshine")
    repl("cd /etc/motd; echo rc=$?", b"\nrc=2")
    repl("cd /no-such-dir; echo rc=$?", b"\nrc=2")
    repl("cd /proc && pwd", b"\n/proc")
    repl("cat meminfo", b"MemTotal:")
    repl("cd /tmp && mkdir d1 && cd d1 && pwd", b"\n/tmp/d1")
    repl("echo line1 > a.txt && echo line2 >> a.txt && cat a.txt", b"\nline1\r\nline2")
    repl("echo over > a.txt && cat a.txt", b"\nover")
    repl("cp a.txt b.txt && cp a.txt b.txt && cat b.txt", b"\nover")
    repl("mv b.txt c.txt && test ! -e b.txt && cat c.txt", b"\nover")
    repl("touch t.txt && stat t.txt && echo touch-ok", b"\ntouch-ok")
    repl("echo pipe-ok | cat", b"\npipe-ok")
    repl("sync && echo sync-ok", b"\nsync-ok")
    repl("cd /tmp && rm d1/a.txt && rm -r d1 && test ! -d d1 && echo clean-ok", b"\nclean-ok")
    repl("cd / && pwd", b"\n/")
    p = recipes.shell_line(s, "sleep 9")
    s.expect("sleep 9", 30.0, start=p)
    after_echo = s.buf.index(b"sleep 9", p) + len(b"sleep 9")
    s.expect("\n", 30.0, start=after_echo)
    s.send(b"\x03")
    s.expect("^C", 30.0, start=p)
    end = s.buf.index(b"^C", p) + 2
    s.expect("ash> ", 30.0, start=end)
    repl("echo $?", b"\n130")
    for key in ("exit\n", b"\x04"):
        p = ctx.mark()
        s.send(key)
        marker = b"init: ash exited code=0"
        s.expect(marker, 30.0, start=p)
        end = s.buf.index(marker, p) + len(marker)
        s.expect("ash> ", 30.0, start=end)
        assert b"rescue> " not in s.buf[p:], "normal logout entered recovery"
        repl("echo session-${W:-fresh}", b"\nsession-fresh")


@gate("41.user.part_cpu", "apsdemo CPU partition throttle/steal + parts table",
      fixture="vm0", isolated=True, weight=2, timeout_s=1080.0)
def gate_user_part_cpu(ctx):
    s = ctx.s
    p = recipes.shell_line(ctx.s, "rttest demo aps")
    s.expect("aps: contend a=", 360.0, start=p)
    s.expect("A-throttled=", 120.0, start=p)
    s.expect("x ok", 60.0, start=p)
    s.expect("aps: solo a=", 270.0, start=p)
    s.expect("A-steals=", 90.0, start=p)
    s.expect("x ok", 60.0, start=p)
    s.expect("cpart demoA budget 20%", 60.0, start=p)

    p = recipes.shell_line(ctx.s, "rtctl parts")
    s.expect("cpart system budget 100%", 90.0, start=p)


@gate("42.user.part_mem", "mprtdemo: memory partition cap (mmap/fork denied, munmap uncharge, exit 0)",
      fixture="vm0", isolated=True, timeout_s=540.0)
def gate_user_part_mem(ctx):
    s = ctx.s
    p = recipes.shell_line(ctx.s, "rttest demo mprt", approve=True)
    s.expect("mprt: mmap 16p ok", 180.0, start=p)
    s.expect("mprt: mmap -12 budget ok", 60.0, start=p)
    s.expect("mprt: fork denied by budget ok", 60.0, start=p)
    s.expect("mprt: mmap after munmap ok", 60.0, start=p)
    s.expect("mprtdemo: reaped code=0 ok", 60.0, start=p)
    s.expect("mpart mpdemo cur 0/16p", 60.0, start=p)
