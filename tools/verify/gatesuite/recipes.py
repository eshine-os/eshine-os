# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Boot/arrival recipes shared by fixtures and scenarios.

These are infrastructure steps, not gate results: a failure here means the
fixture could not be established and the affected gates are BLOCKED.
"""

from __future__ import annotations

import os
import re
import time

from .artifacts import Env
from .session import FloodError


def qemu_args(env: Env, sock: str, *,
              with_linux: bool = True,
              gdb_port: int | None = None) -> list[str]:
    build = os.path.join(env.repo, "build", "qemu_virt", env.profile)
    path = os.path.join(build, "resources", "qemu.args")
    with open(path, encoding="ascii") as config:
        machine = config.readline().split()
        rtos_pa, guest_pa, image_pa, initrd_pa = config.readline().split()
        limits = list(map(int, config.readline().split()))
    files = [env.rtos_bin, env.guest2]
    if with_linux:
        files.extend([env.linux_img, env.initramfs])
    for i, file in enumerate(files):
        if i >= 2 and not os.path.exists(file):
            continue
        size = os.path.getsize(file)
        if not 0 < size <= limits[i]:
            raise ValueError(f"{file}: {size} bytes outside loader limit {limits[i]}")
    args = [
        env.qemu,
        "-M", "virt,virtualization=on,gic-version=3",
        *machine,
        "-nic", "none",  # Avoid the default PCI NIC and its option ROM.
        "-display", "none", "-monitor", "none",
        "-kernel", env.elf,
        "-device", f"loader,file={env.rtos_bin},addr={rtos_pa},force-raw=on",
        "-device", f"loader,file={env.guest2},addr={guest_pa},force-raw=on",
    ]
    if with_linux:
        if os.path.exists(env.linux_img):
            args += ["-device",
                     f"loader,file={env.linux_img},addr={image_pa},force-raw=on"]
        if os.path.exists(env.initramfs):
            args += ["-device",
                     f"loader,file={env.initramfs},addr={initrd_pa},force-raw=on"]
    args += ["-chardev", "socket,id=ser0,path=%s,server=on,wait=on" % sock,
             "-serial", "chardev:ser0"]
    if gdb_port is not None:
        args += ["-gdb", "tcp::%d" % gdb_port]
    return args


def boot_host(s, env: Env, *, timeout_s: float = 30.0) -> None:
    """Session start already consumed the banner; wait for the host prompt."""
    if env.banner not in s.buf:
        s.expect(env.banner, timeout_s)
    s.expect("hypervisor> ", timeout_s)


def wait_quiet(s, *, quiet_s: float = 0.25, timeout_s: float = 5.0,
               anchor: str | bytes = "svc: governed") -> None:
    """Wait until the VM0 boot output quiesces (or the anchor appears).

    Quiet boots may never print the service marker.
    """
    import socket

    anchor_b = anchor.encode() if isinstance(anchor, str) else anchor
    deadline = time.monotonic() + timeout_s
    last_len = len(s.buf)
    quiet_since = time.monotonic()
    while time.monotonic() < deadline:
        if anchor_b and anchor_b in s.buf:
            return
        try:
            s.recv(timeout=0.1)
        except socket.timeout:
            if time.monotonic() - quiet_since > quiet_s:
                return
            continue
        except (ConnectionError, OSError):
            return
        if len(s.buf) != last_len:
            last_len = len(s.buf)
            quiet_since = time.monotonic()


def _approval_fields(command: str) -> list[bytes]:
    """Match the kernel's operation, name and value before accepting a request."""
    tool, *args = command.encode().split()
    value = b"0"
    if tool == b"rttest":
        if args[0] != b"demo":
            args.insert(0, b"test")
    elif tool == b"rtctl":
        if args[:2] == [b"ham", b"add"]:
            value = args.pop()
        elif args == [b"kdump"]:
            value = b"1"
    else:
        raise AssertionError(f"unexpected management client: {tool!r}")
    return [*args, b"value=" + value]


def shell_line(s, command: str, *, approve: bool = False) -> int:
    """Send one console line. Only explicit test cases may approve an operation."""
    p = s.mark()
    data = command if command.endswith("\n") else command + "\n"
    (s.send_guest if len(data) > 16 else s.send)(data)
    if approve:
        s.expect("approve Ctrl-G, deny Ctrl-C", 30.0, start=p)
        requests = [line.split()[2:] for line in s.buf[p:].splitlines()
                    if line.startswith(b"admin: pid=")]
        if requests != [_approval_fields(command)]:
            raise AssertionError(f"unexpected approval for {command!r}: {requests!r}")
        s.send(b"\x07")
    return p


def vm0_ready(s, env: Env, *, attach: bool = True,
              boot_timeout_s: float = 30.0) -> None:
    """Create and run VM0, wait for init/services, optionally attach."""
    p = s.mark()
    s.send("vmcreate 0\n")
    s.expect("vm0: CREATED", 30.0, start=p)
    p = s.mark()
    s.send("vmrun 0\n")
    s.expect("[vm0] eshine-rtos", boot_timeout_s, start=p)
    s.expect("[vm0] rtos: up (eshine-rtos", boot_timeout_s, start=p)
    s.expect("srv: pm bound stdio", boot_timeout_s, start=p)
    s.expect("init: inittab processed", boot_timeout_s, start=p)
    if s.flooded(p):
        raise FloodError("all-space flood during VM0 boot: %r"
                         % s.buf[p:][-500:])
    if attach:
        wait_quiet(s)
        attach_vm(s, 0, "\r\nash> ", pre_sleep_s=0.0,
                  wake_retries=6, timeout_s=25.0)


def vm1_boot(s, env: Env, *, timeout_s: float = 60.0) -> None:
    """Create/run VM1 and wait for its banner; console stays on the host."""
    p = s.mark()
    s.send("vmcreate 1\n")
    s.expect("vm1: CREATED", 30.0, start=p)
    p = s.mark()
    s.send("vmrun 1\n")
    s.expect("hypervisor> ", 30.0, start=p)
    s.expect("[vm1] eshine-guest VM1", timeout_s, start=p)
    s.expect("[vm1] uart irq on", timeout_s, start=p)


def vm1_ready(s, env: Env, *, timeout_s: float = 60.0) -> None:
    vm1_boot(s, env, timeout_s=timeout_s)
    attach_vm(s, 1, "\nvm1> ", pre_sleep_s=0.0,
              wake_retries=6, timeout_s=25.0)


def vm2_ready(s, env: Env, *, timeout_s: float = 300.0) -> None:
    p = s.mark()
    s.send("vmcreate 2\n")
    s.expect("vm2: CREATED", 30.0, start=p)
    p = s.mark()
    s.send("vmrun 2\n")
    s.expect("Booting Linux on physical CPU", timeout_s, start=p)
    s.expect("smp: Brought up 1 node, 2 CPUs", timeout_s, start=p)
    s.expect("Freeing unused kernel memory", timeout_s, start=p)
    s.expect("Run /init as init process", timeout_s, start=p)
    attach_vm(s, 2, "~ # ", pre_sleep_s=0.0,
              wake_retries=8, timeout_s=90.0)


def _pump_until(s, payload: str | bytes, anchor: str | bytes, *,
                timeout_s: float, start: int, max_tries: int | None = None,
                check_flood: bool = False,
                forbid: bytes | None = None,
                forbid_msg: str | None = None,
                err_msg: str) -> None:
    deadline = time.monotonic() + timeout_s
    last: Exception | None = None
    tries = 0
    while time.monotonic() < deadline:
        if max_tries is not None and tries >= max_tries:
            break
        if forbid is not None and forbid in s.buf[start:]:
            raise AssertionError(
                forbid_msg or ("forbidden prompt %r appeared" % (forbid,)))
        if check_flood and s.flooded(start):
            raise FloodError("all-space flood at console attach: %r"
                             % s.buf[start:][-500:])
        s.send(payload)
        tries += 1
        try:
            s.expect(anchor, min(1.5, max(0.2, deadline - time.monotonic())),
                     start=start)
            return
        except TimeoutError as e:
            last = e
            if forbid is not None and forbid in s.buf[start:]:
                raise AssertionError(
                    forbid_msg or ("forbidden prompt %r appeared" % (forbid,))) from e
            if check_flood and s.flooded(start):
                raise FloodError("all-space flood at console attach: %r"
                                 % s.buf[start:][-500:])
    if forbid is not None and forbid in s.buf[start:]:
        raise AssertionError(
            forbid_msg or ("forbidden prompt %r appeared" % (forbid,)))
    if check_flood and s.flooded(start):
        raise FloodError("all-space flood while waiting for %r: %r"
                         % (anchor, s.buf[start:][-500:]))
    raise TimeoutError(err_msg % s.buf[start:][-4000:].decode(errors="replace")) from last


def attach_vm(s, vm_id: int, prompt: str | bytes, *,
              pre_sleep_s: float = 0.0, wake_retries: int = 8,
              timeout_s: float = 60.0) -> None:
    """Switch the console to a guest and wake its shell prompt.

    Require a complete prompt so partial boot output cannot match.
    """
    prompt_b = prompt.encode() if isinstance(prompt, str) else prompt
    reject_rescue = vm_id == 0 and b"rescue> " not in prompt_b
    forbid = b"rescue> " if reject_rescue else None
    forbid_msg = (
        "unexpected rescue> prompt during VM0 attach (busybox missing from ramfs/rtos.bin)"
        if reject_rescue else None
    )
    p_console = s.mark()
    s.send("vmconsole %d\n" % vm_id)
    s.expect("console -> vm", timeout_s, start=p_console)
    if reject_rescue and b"rescue> " in s.buf[p_console:]:
        raise AssertionError(forbid_msg)
    if pre_sleep_s:
        time.sleep(pre_sleep_s)
    p = s.mark()
    # A lost wake byte can consume the entire attach timeout. Bound each wait
    # as well as the total number of attempts.
    max_tries = max(1, wake_retries) * 5
    _pump_until(
        s, "\n", prompt, timeout_s=timeout_s, start=p, max_tries=max_tries,
        check_flood=True,
        forbid=forbid,
        forbid_msg=forbid_msg,
        err_msg=("wake prompt %r never appeared after %d retries; "
                 "output so far:\n%%s" % (prompt, max_tries)))
    if reject_rescue and b"rescue> " in s.buf[p:]:
        raise AssertionError(forbid_msg)


def escape_pump(s, anchor: str | bytes = "console -> host", *,
                timeout_s: float = 25.0) -> None:
    """Send the 0x1d escape and re-send until the anchor appears.

    A dropped escape byte leaves the console attached to the guest.
    """
    p = s.mark()
    _pump_until(
        s, b"\x1d", anchor, timeout_s=timeout_s, start=p,
        err_msg="escape anchor %r never appeared; output so far:\n%%s" % (anchor,))


def escape_to_host(s, *, timeout_s: float = 25.0) -> None:
    escape_pump(s, "console -> host", timeout_s=timeout_s)


def wake_host(s, *, timeout_s: float = 25.0) -> None:
    """Wake the host shell after a guest death (owner already NULL).

    A fault/off teardown returns the console to the host without
    printing a prompt (vm_stop sets sched_console_owner = NULL), and
    0x1d is only an escape while a guest still owns the console.  Pump
    newlines to run the host shell's line loop and print `hypervisor> `.
    """
    p = s.mark()
    _pump_until(
        s, "\n", "hypervisor> ", timeout_s=timeout_s, start=p,
        err_msg="host prompt never appeared after guest death; output so far:\n%s")


def hotkey(s, key: str, *, expect_vm: bool = True,
           timeout_s: float = 5.0) -> None:
    p = s.mark()
    s.send(b"\x1e" + key.encode())
    s.expect("console -> vm" if expect_vm else "console -> host",
             timeout_s, start=p)


def console_line(s, text: str) -> int:
    data = text if text.endswith("\n") else text + "\n"
    p = len(s.buf)
    if len(data) > 16:
        s.send_guest(data)
    else:
        s.send(data)
    return p


def linux_check(s, command: str, expected: str, timeout_s: float = 30.0) -> str:
    p = console_line(s, command)
    s.expect("~ # ", timeout_s, start=p)
    output = s.buf[p:].replace(b"\r", b"").decode(errors="replace")
    if expected not in output.splitlines():
        raise AssertionError(f"missing {expected!r} in {output[-800:]!r}")
    return output


def expect_exchange(s, p):
    s.expect("xvm: waiting for vm0", 45.0, start=p)
    s.expect("xvm: got 'ping from vm0'", 45.0, start=p)
    s.expect("xvm: acked", 30.0, start=p)
    s.expect("vm1> ", 30.0, start=p)


def check_revocation(fault):
    match = re.search(rb"fault: ESR=0x([0-9a-f]+) FAR=0x([0-9a-f]+) "
                      rb"HPFAR=0x([0-9a-f]+)", fault)
    assert match, "missing guest abort syndrome"
    esr, far, hpfar = (int(value, 16) for value in match.groups())
    assert esr >> 26 == 0x24 and esr & 0x3f == 0x06, (
        "expected lower-EL data abort with L2 translation fault: ESR=%#x" % esr)
    assert far & ~0xfff == 0x41200000 and hpfar << 8 == 0x41200000, (
        "expected safeshm access fault: FAR=%#x HPFAR=%#x" % (far, hpfar))
    assert b"xvm: got" not in fault and b"xvm: acked" not in fault, (
        "guest accessed safeshm after revocation")
