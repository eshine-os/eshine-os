# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""VM2 Linux 6.6 boot, multi-world concurrency/hotkeys, and cross-VM networking gates."""

from __future__ import annotations

import hashlib
import os
import re
import secrets
import socket
import time

from .. import artifacts, recipes, serial
from ..registry import gate


def _attach(s, vm_id: int, prompt: str) -> None:
    recipes.attach_vm(s, vm_id, prompt, pre_sleep_s=0.0,
                      wake_retries=6, timeout_s=60.0)


@gate("52.vm2.linux_boot", "VM2 Linux SMP boot, VM1 spin preemption, VM0 hb concurrency, userland & musl",
      fixture="host", artifacts=("elf", "linux"), isolated=True,
      weight=30, timeout_s=480.0)
def gate_vm2_linux_boot(ctx):
    s = ctx.s
    recipes.vm0_ready(s, ctx.env, attach=False)
    recipes.vm1_boot(s, ctx.env)

    p = recipes.console_line(s, "vmcreate 2")
    s.expect("vm2: CREATED", 45.0, start=p)
    p_run2 = recipes.console_line(s, "vmrun 2")
    s.expect("Booting Linux on physical CPU", 270.0, start=p_run2)
    p_boot = s.buf.index(b"Booting Linux on physical CPU", p_run2)

    for needle, tmo in (
        ("smp: Brought up 1 node, 2 CPUs", 360.0),
        ("CPU1: Booted secondary processor", 30.0),
        ("Machine model: eshine-os,vm", 90.0),
        ("arch_timer: cp15 timer(s) running at 62.50MHz (virt)", 90.0),
        ("clocksource: arch_sys_counter", 90.0),
        ("GICv3: CPU0: found redistributor 0", 90.0),
        ("printk: console [ttyAMA0] enabled", 180.0),
        ("virtio_blk virtio0: [vda] 128 512-byte logical blocks", 270.0),
        ("Freeing unused kernel memory", 180.0),
        ("Run /init as init process", 90.0),
    ):
        s.expect(needle, tmo, start=p_boot)

    recipes.attach_vm(s, 2, "~ # ", pre_sleep_s=0.0,
                      wake_retries=8, timeout_s=90.0)

    p_tok = ctx.mark()
    tok = "LINUX15TK%d" % (os.getpid() + 2)
    s.send_guest(("echo " + tok + "\n").encode())
    s.expect(tok.encode(), 90.0, start=p_tok)
    p_after = s.buf.index(tok.encode(), p_tok) + len(tok)
    s.expect("~ # ", 90.0, start=p_after)
    if s.buf[p_tok:].count(tok.encode()) < 2:
        raise AssertionError("guest shell token echo incomplete: %r"
                             % s.buf[p_tok:][-1500:])

    p_cpu = ctx.mark()
    s.send_guest(b"cat /proc/cpuinfo\n")
    s.expect("processor\t: 1", 60.0, start=p_cpu)
    s.expect("~ # ", 90.0, start=p_cpu)
    if b"CPU part\t: 0xd07" not in s.buf[p_cpu:]:
        raise AssertionError("/proc/cpuinfo missing cortex-a57 proof: %r"
                             % s.buf[p_cpu:][-1200:])

    p_hello = ctx.mark()
    s.send("/bin/hello\n")
    s.expect("musl: hello from /bin/hello", 60.0, start=p_hello)
    s.expect("musl: fmt proof 6*7=42", 30.0, start=p_hello)
    s.expect("~ # ", 30.0, start=p_hello)
    recipes.escape_to_host(s, timeout_s=45.0)

    p_vs0 = recipes.console_line(s, "vmstat")
    pe0 = serial.vmstat_preempts(s, p_vs0, 30.0)

    recipes.attach_vm(s, 2, "~ # ", pre_sleep_s=0.0,
                      wake_retries=8, timeout_s=60.0)
    p_emit = recipes.console_line(
        s,
        '(p=""; while :; do read u _ < /proc/uptime; t=${u%?}; '
        'case "$t" in "$p"|*[13579]) continue;; esac; '
        'cat /tmp/p52.stop 2>/dev/null && break; '
        'p=$t; echo PAR52:$u; done) &'
    )
    s.expect_regex(rb"PAR52:([0-9]+\.[0-9]+)", 30.0, start=p_emit)
    recipes.escape_to_host(s, timeout_s=45.0)

    _attach(s, 1, "\nvm1> ")

    p_spin = recipes.console_line(s, "spin")
    s.expect("spinning...", 45.0, start=p_spin)
    a = s.buf.index(b"spinning...", p_spin) + len(b"spinning...")
    s.expect("spun 3G iters (preempted ok)", 180.0, start=a)
    window = s.buf[a:s.buf.index(b"spun 3G iters", a)]
    stamps = re.findall(rb"\[vm2\] PAR52:([0-9]+\.[0-9]+)", window)
    ts = [float(x) for x in stamps]
    if len(ts) < 3 or ts != sorted(ts) or len(set(ts)) != len(ts):
        raise AssertionError(
            "parallel proof failed: %d vm2 ticks in spin window: %r"
            % (len(ts), window[:400]))

    p = recipes.console_line(s, "host")
    s.expect("console -> host", 45.0, start=p)

    recipes.attach_vm(s, 2, "~ # ", pre_sleep_s=0.0,
                      wake_retries=8, timeout_s=60.0)
    p_stop = recipes.console_line(s, '> /tmp/p52.stop; wait; echo "P52""STOPPED"')
    s.expect("P52STOPPED", 30.0, start=p_stop)
    p_stopped = s.buf.index(b"P52STOPPED", p_stop) + len(b"P52STOPPED")
    s.expect("~ # ", 30.0, start=p_stopped)
    recipes.escape_to_host(s, timeout_s=45.0)

    p_vs1 = recipes.console_line(s, "vmstat")
    pe1 = serial.vmstat_preempts(s, p_vs1, 30.0)
    if pe1 - pe0 < 2:
        raise AssertionError("spin crossed %d quantum(s) (pe0=%d pe1=%d)"
                             % (pe1 - pe0, pe0, pe1))

    _attach(s, 1, "\nvm1> ")
    p_storm = ctx.mark()
    for i in range(10):
        s.send("echo storm%03d\n" % i)
        time.sleep(0.3)
    end = time.time() + 2
    while time.time() < end:
        try:
            s.recv(0.2)
        except socket.timeout:
            pass
    w = s.buf[p_storm:]
    intact = sum(1 for i in range(10) if ("storm%03d" % i).encode() in w)
    if intact != 10:
        raise AssertionError("echo storm %d/10 intact: %r" % (intact, w[:400]))

    p = recipes.console_line(s, "host")
    s.expect("console -> host", 45.0, start=p)

    _attach(s, 0, "\r\nash> ")
    p_hb = ctx.mark()
    end = time.time() + 3.5
    next_hb = time.time() + 0.5
    while time.time() < end:
        if time.time() >= next_hb:
            s.send("rtctl hb\n")
            next_hb += 1.5
        try:
            s.recv(0.5)
        except socket.timeout:
            pass
    ticks = [int(x) for x in re.findall(rb"rtos: alive tick=(\d+)", s.buf[p_hb:])]
    if len(ticks) < 2:
        raise AssertionError("hb replies < 2 in dual-guest window: %r"
                             % s.buf[p_hb:][-300:])
    if ticks != sorted(ticks) or len(set(ticks)) != len(ticks):
        raise AssertionError("hb tick values not strictly increasing: %r" % ticks)
    recipes.escape_to_host(s, timeout_s=45.0)


@gate("53.vm2.multi_world", "VM0+VM1+VM2 md5sum parity, ctrl-^ hotkeys, gdump ARMd, vmkill 2 authority",
      fixture="multi", artifacts=("elf", "linux", "busybox"), isolated=True,
      weight=1, timeout_s=450.0)
def gate_vm2_multi_world(ctx):
    s = ctx.s
    motd_md5 = b"f6f062e1b6748d300d9e6550b7e3ba53"

    recipes.hotkey(s, "0", timeout_s=120.0)
    p = ctx.mark()
    s.send("\n")
    s.expect("ash> ", 30.0, start=p)

    m0 = None
    for attempt in range(2):
        p_m = recipes.console_line(s, "/bin/busybox md5sum /etc/motd")
        s.expect("  /etc/motd", 120.0, start=p_m)
        m0 = re.search(rb"([0-9a-f]{32})  /etc/motd", s.buf[p_m:])
        if m0 and m0.group(1) == motd_md5:
            break
        if attempt == 0:
            time.sleep(0.3)
    if m0 is None:
        raise AssertionError("vm0 md5sum output missing")

    p_hb = recipes.console_line(s, "rtctl hb")
    s.expect("rtos: alive", 30.0, start=p_hb)

    recipes.hotkey(s, "1", timeout_s=120.0)
    recipes.hotkey(s, "2", timeout_s=120.0)
    time.sleep(1.0)
    p_bb = recipes.console_line(s, "md5sum /bin/busybox")
    s.expect("  /bin/busybox", 90.0, start=p_bb)
    mb2 = re.search(rb"([0-9a-f]{32})  /bin/busybox", s.buf[p_bb:])
    p_motd = recipes.console_line(s, "md5sum /etc/motd")
    s.expect("  /etc/motd", 45.0, start=p_motd)
    m2h = re.search(rb"([0-9a-f]{32})  /etc/motd", s.buf[p_motd:])

    if mb2 is None or m2h is None:
        raise AssertionError("vm2 md5sum output missing (busybox=%r motd=%r)"
                             % (mb2 and mb2.group(1), m2h and m2h.group(1)))
    try:
        with open(artifacts.BB, "rb") as bf:
            bb_hash = hashlib.md5(bf.read()).hexdigest().encode()
    except OSError as e:
        raise AssertionError("host busybox unreadable: %s" % e) from e
    if mb2.group(1) != bb_hash or m0.group(1) != m2h.group(1):
        raise AssertionError(
            "dual-world hash mismatch (vm2=%s want=%s motd vm0=%s vm2=%s)"
            % (mb2.group(1).decode(), bb_hash.decode(),
               m0.group(1).decode(), m2h.group(1).decode()))

    p_h = ctx.mark()
    recipes.hotkey(s, "h", expect_vm=False, timeout_s=30.0)
    s.expect("console -> host\r\nhypervisor> ", 30.0, start=p_h)

    p_gd = recipes.console_line(s, "gdump 58080038 4")
    s.expect("0000000000000041 0000000000000052", 90.0, start=p_gd)
    if b"000000000000004d 0000000000000064" not in s.buf[p_gd:]:
        raise AssertionError("arm64 Image magic 'ARMd' wrong: %r"
                             % s.buf[p_gd:][-200:])

    p_k = recipes.console_line(s, "vmkill 2")
    s.expect("killed (host authority)", 45.0, start=p_k)
    serial.tick_pair(s, "post-linux tick")
    serial.token_echo(s, "ESHINEOK%d" % (os.getpid() + 3))


@gate("54.net.vm0_vm2_udp", "vmnet private link, VM2 eth0/MAC probe, VM0<->VM2 AF_INET UDP twice across close",
      fixture="host", artifacts=("elf", "linux-udp"), isolated=True,
      weight=21, timeout_s=240.0)
def gate_net_vm0_vm2_udp(ctx):
    s = ctx.s
    token = secrets.token_hex(5)

    p = recipes.console_line(s, "help vmnet")
    s.expect("Usage: vmnet <on|off>", 15.0, start=p)
    p = recipes.console_line(s, "vmnet on")
    s.expect("vmnet: private link enabled", 15.0, start=p)
    recipes.vm0_ready(s, ctx.env, attach=False)
    recipes.vm2_ready(s, ctx.env)

    p = recipes.console_line(s, "ls /sys/class/net")
    s.expect("eth0", 60.0, start=p)
    p = recipes.console_line(s, "cat /sys/class/net/eth0/address")
    s.expect("52:55:0a:00:02:58", 60.0, start=p)

    p = recipes.console_line(s, "ifconfig eth0 10.0.0.2 netmask 255.255.255.0 up")
    s.expect("~ # ", 20.0, start=p)
    p = recipes.console_line(s, f"/bin/udpdemo server {token} &")
    s.expect(f"udp vm2 ready {token}", 15.0, start=p)

    recipes.escape_to_host(s)
    recipes.attach_vm(s, 0, "\r\nash> ")
    p = recipes.console_line(s, f"/bin/udpdemo client {token}")
    s.expect(f"udp vm0 sent {token}", 12.0, start=p)
    recipes.escape_to_host(s)
    for round_no in (1, 2):
        for vm in ("vm2", "vm0"):
            s.expect(f"udp {vm} round {round_no} verified {token}",
                     30.0, start=p)

    p = recipes.console_line(s, "vmnet off")
    s.expect("vmnet: stop VM0 and VM2 first", 15.0, start=p)
    for vmid in (0, 2):
        p = recipes.console_line(s, f"vmkill {vmid}")
        s.expect("killed (host authority)", 15.0, start=p)
    p = recipes.console_line(s, "vmnet off")
    s.expect("vmnet: private link disabled", 15.0, start=p)
