# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Opt-in QEMU experiments, outside the gate registry."""
import argparse
from contextlib import contextmanager
import json
from pathlib import Path
import platform
import re
import secrets
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools/verify"))
from gatesuite import recipes
from gatesuite.artifacts import artifact_problems, load_env
from gatesuite.fixtures import FullLinuxFixture, HostFixture
from gatesuite.gates.full_linux import boot, host, running, shell, ticks
from gatesuite.session import QemuSession


def emit(**record):
    print(json.dumps(record), flush=True)


@contextmanager
def world(profile):
    if not __debug__:
        raise RuntimeError("assertions required")
    env = load_env({"ESHINE_PROFILE": profile})
    full = profile == "8c4g"
    tags = ("8c4g", "busybox") if full else ("elf", "busybox", "linux-udp")
    missing = [msg for tag in tags for msg in artifact_problems(tag, env)]
    if missing:
        raise SystemExit("BLOCKED\n" + "\n".join(missing))
    out = Path(tempfile.mkdtemp(dir=env.work, prefix="domains-"))
    fixture = FullLinuxFixture() if full else HostFixture()
    with tempfile.TemporaryDirectory() as tmp:
        sock = str(Path(tmp) / "uart")
        cmd = fixture.qemu_args(env, sock)
        emit(profile=profile, host=platform.platform(), version=env.version,
             qemu=subprocess.check_output([env.qemu, "--version"], text=True).splitlines()[0],
             serial=str(out / "serial.log"))
        with QemuSession(cmd, sock, str(out / "serial.log")) as s:
            s.start(env.banner, retries=1)
            fixture.prepare(s, env)
            yield s, env


def query(s, line):
    return host(s, line, "hypervisor> ").decode(errors="replace").replace("\r", "")


def generation(s, vm, state="VM_RUNNING"):
    info = query(s, f"vmstat {vm}")
    match = re.search(fr"vm{vm}: state={state} generation=0x([0-9a-f]+)", info)
    assert match, info
    return int(match[1], 16), info


def tables(s, vm):
    data = query(s, f"vms2 {vm}")
    match = re.search(r"s2 ram l2=0x([0-9a-f]+)\n .* tables=(\d+) pool=(\d+)/", data)
    assert match, data
    return int(match[1], 16), int(match[2]), int(match[3])


def accounting(data):
    assert "frt: frame=100ms (10 ticks)" in data
    rows = {}
    for vm, used_budget, used, throttled, load, vi, mode in re.findall(
            r"vm(\d+)(?:\.vcpu\d+)?: budget=(\d+) used=(\d+) throttled=(\d+) "
            r"load=(\d+)% vcpu=(\d+) (budget|dedicated)", data):
        key = f"{vm}.{vi}"
        assert key not in rows
        assert (int(used_budget), mode) == ((5, "budget") if key == "0.0" else (0, "dedicated"))
        assert int(load) <= 100 and (mode == "budget" or int(throttled) == 0)
        rows[key] = dict(budget=int(used_budget), used=int(used), throttled=int(throttled),
                         load_pct=int(load), mode=mode)
    assert set(rows) == {f"{v}.{i}" for v in range(3) for i in range(2)}, data
    return rows


def snapshot(s, stopped=None):
    rows = accounting(query(s, "vmstat"))
    result = {}
    for vm, (a, b) in enumerate(((0, 3), (4, 5), (1, 2))):
        dead = vm == stopped
        gen, info = generation(s, vm, "VM_DEAD" if dead else "VM_RUNNING")
        assert f"vcpu0=pcpu{a} vcpu1=pcpu{b}" in info and "vpci_configured=0" in info, info
        if dead:
            assert "no live stage-2 table" in query(s, f"vms2 {vm}")
            continue
        desc, count, pool = tables(s, vm)
        assert count and desc & 1 and desc & 0x0000ffffffe00000 == (0x50000000, 0x80000000, 0xc0000000)[vm]
        result[vm] = (gen, desc, count, pool)
    emit(stopped=stopped, accounting=rows, domains=result)
    return result


def progress(s, vms):
    for vm in sorted(vms):
        recipes.attach_vm(s, vm, "# " if vm else "ash> ")
        assert b"musl: hello from /bin/hello" in shell(s, "/bin/hello")
        recipes.escape_pump(s)


def recovery(s):
    report = json.loads((ROOT / "build/qemu_virt/8c4g/resources/8c4g/report.json").read_text())
    assert [g["vnet"] for g in report["guests"]] == [True, False, True]
    boot(s)
    for vm in range(3):
        before = snapshot(s)
        peers = before.keys() - {vm}
        progress(s, peers)
        host(s, f"vmkill {vm}", "killed (host authority)")
        down = snapshot(s, vm)
        for peer in peers:
            assert down[peer][:3] == before[peer][:3]
            assert down[peer][3] == before[peer][3] - before[vm][2]
        progress(s, peers)
        host(s, f"vmcreate {vm}", f"vm{vm}: CREATED")
        host(s, f"vmrun {vm}", "Linux userland ready" if vm else "rtos: up")
        progress(s, before)
        after = snapshot(s)
        for i in before:
            assert after[i][0] == before[i][0] + (i == vm)
            assert after[i][1:] == before[i][1:]
        running(s)


def latency(data, count):
    assert re.search(rb"^FIFO50 \d+$", data, re.M)
    rows = re.findall(rb"^(\d+) (\d+)$", data, re.M)
    assert [int(i) for i, _ in rows] == list(range(1, count + 1))
    series = [int(ns) for _, ns in rows]
    period = 10_000_000
    return dict(period_ns=period, samples=count, lateness_ns=series, max_ns=max(series),
                p99_ns=sorted(series)[(99 * count - 1) // 100],
                late_periods=sum(n >= period for n in series),
                missed=sum(n // period for n in series))


def realtime(s):
    boot(s)
    for loaded in (False, True):
        recipes.attach_vm(s, 2, "# ")
        shell(s, "test $(uname -r) = 6.6.0")
        if loaded:
            shell(s, "yes >/dev/null & a=$!; yes >/dev/null & b=$!; kill -0 $a $b")
            before = ticks(s)
        recipes.escape_pump(s)
        recipes.attach_vm(s, 1, "# ")
        shell(s, "test $(uname -r) = 6.6.0-rt15 && test $(cat /sys/kernel/realtime) = 1")
        data = shell(s, "chrt -f 50 rt-period | head -n 101 >/tmp/rt && cat /tmp/rt")
        recipes.escape_pump(s)
        if loaded:
            recipes.attach_vm(s, 2, "# ")
            after = ticks(s)
            assert all(y > x for x, y in zip(before, after))
            shell(s, "kill $a $b")
            recipes.escape_pump(s)
        emit(vm2_workers=2 if loaded else 0, vm1="6.6.0-rt15 FIFO50", **latency(data, 100))
    running(s)


def exchange(s):
    recipes.attach_vm(s, 1, "\nvm1> ")
    p = recipes.shell_line(s, "xvm")
    s.expect("xvm: got 'ping from vm0'", 30, start=p)
    s.expect("xvm: acked", 30, start=p)
    recipes.escape_pump(s)


def revoke(s, env):
    host(s, "xvmacl 1 off", "xvm: window revoked")
    recipes.attach_vm(s, 1, "\nvm1> ")
    p = recipes.shell_line(s, "xvm")
    s.expect("vm1: faulted -> VM_DEAD", 30, start=p)
    fault = bytes(s.buf[p:])
    match = re.search(rb"fault: ESR=0x([0-9a-f]+) FAR=0x([0-9a-f]+) HPFAR=0x([0-9a-f]+)", fault)
    assert match and b"xvm: acked" not in fault, fault
    esr, far, hpfar = (int(x, 16) for x in match.groups())
    assert esr >> 26 == 0x24 and esr & 63 == 6
    assert far & ~4095 == hpfar << 8 == 0x41200000
    recipes.wake_host(s, timeout_s=25)
    generation(s, 1, "VM_DEAD")
    host(s, "xvmacl 1 on", "xvm: window granted")
    recipes.vm1_boot(s, env)
    exchange(s)


class Soak:
    """One serial owner dispatches background jobs and joins them before sampling."""
    def __init__(self, s, env):
        self.s, self.env = s, env
        self.boot = secrets.token_hex(12)
        host(s, "vmnet on", "vmnet: private link enabled")
        recipes.vm0_ready(s, env, attach=True)
        recipes.escape_pump(s)
        recipes.vm1_boot(s, env)
        recipes.vm2_ready(s, env)
        shell(s, "ifconfig eth0 10.0.0.2 netmask 255.255.255.0 up")
        recipes.escape_pump(s)
        self.generations = self.current()
        self.round()  # Warm all three paths before the baseline.

    def current(self):
        return [generation(self.s, vm)[0] for vm in range(3)]

    def pools(self):
        s = self.s
        assert self.current() == self.generations
        samples = [tables(s, vm) for vm in range(3)]
        assert len({row[2] for row in samples}) == 1
        used = {f"vm{i}_tables": row[1] for i, row in enumerate(samples)}
        used["stage2"] = samples[0][2]
        return dict(boot=self.boot, generations=self.generations.copy(), used=used)

    def round(self):
        s = self.s
        s.gate_deadline = time.monotonic() + 120
        token = secrets.token_hex(5)
        exchange(s)
        recipes.attach_vm(s, 2, "~ # ")
        p = recipes.shell_line(s, f"/bin/udpdemo server {token} & srv=$!")
        s.expect(f"udp vm2 ready {token}", 15, start=p)
        recipes.escape_pump(s)
        recipes.attach_vm(s, 0, "ash> ")
        p = recipes.shell_line(s, f"/bin/hello & job=$!; /bin/udpdemo client {token} & cli=$!")
        s.expect(f"udp vm0 sent {token}", 15, start=p)
        recipes.escape_pump(s)
        revoke(s, self.env)
        self.generations[1] += 1
        for i in (1, 2):
            for vm in (0, 2):
                s.expect(f"udp vm{vm} round {i} verified {token}", 30, start=p)
        s.expect("musl: hello from /bin/hello", 15, start=p)
        recipes.attach_vm(s, 0, "ash> ")
        shell(s, "wait $job && wait $cli")
        recipes.escape_pump(s)
        recipes.attach_vm(s, 2, "~ # ")
        shell(s, "wait $srv")
        recipes.escape_pump(s)
        assert self.current() == self.generations
        s.gate_deadline = None
        s.buf.clear()  # QemuSession keeps the complete serial log on disk.


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("experiment", choices=("recovery", "rt"))
    args = parser.parse_args()
    with world("8c4g") as (session, _):
        (recovery if args.experiment == "recovery" else realtime)(session)
