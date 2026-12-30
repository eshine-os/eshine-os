# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Persistent four-core workload adapter."""
import secrets
import time

from three_domain import generation, host, recipes, shell, tables


def exchange(s):
    recipes.attach_vm(s, 1, "\nvm1> ")
    p = recipes.shell_line(s, "xvm")
    recipes.expect_exchange(s, p)
    recipes.escape_pump(s)


def revoke(s, env):
    host(s, "xvmacl 1 off", "xvm: window revoked")
    recipes.attach_vm(s, 1, "\nvm1> ")
    p = recipes.shell_line(s, "xvm")
    s.expect("vm1: faulted -> VM_DEAD", 30, start=p)
    recipes.check_revocation(s.buf[p:])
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
        # ash opens /dev/null for background jobs. VM0 has no such device.
        # A foreground pipeline runs both children and reaps them together.
        p = recipes.shell_line(s, "{ /bin/hello && echo hello-$?; } >&2 | "
                               f"/bin/udpdemo client {token}; echo client-$?")
        s.expect(f"udp vm0 sent {token}", 15, start=p)
        recipes.escape_pump(s)
        revoke(s, self.env)
        self.generations[1] += 1
        for i in (1, 2):
            for vm in (0, 2):
                s.expect(f"udp vm{vm} round {i} verified {token}", 30, start=p)
        s.expect("musl: hello from /bin/hello", 15, start=p)
        s.expect("hello-0", 15, start=p)
        s.expect("client-0", 15, start=p)
        recipes.attach_vm(s, 2, "~ # ")
        shell(s, "wait $srv")
        recipes.escape_pump(s)
        assert self.current() == self.generations
        s.gate_deadline = None
        s.buf.clear()  # QemuSession keeps the complete serial log on disk.
