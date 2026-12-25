# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Optional dual Linux recovery and interference experiment on 8c1g."""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from gatesuite import recipes
from gatesuite.session import QemuSession

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from image.cpio_newc import pack_entry, trailer


def build_probe(out):
    init = out / 'init'
    subprocess.run(['aarch64-linux-gnu-gcc', '-Os', '-ffreestanding', '-static',
                    '-nostdlib', '-fno-stack-protector', '-Wall', '-Werror',
                    'tools/verify/dual_probe.c', '-o', init], check=True)
    archive = (pack_entry('./init', init.read_bytes(), mode=0o100755, ino=1)
               + pack_entry('dev', b'', mode=0o40755, ino=2)
               + pack_entry('dev/console', b'', mode=0o20600, ino=3, rmaj=5, rmin=1)
               + trailer())
    path = out / 'initrd'
    path.write_bytes(archive.ljust(8 << 20, b'\0'))
    return str(path)


def experiment(s, rounds):
    def command(line, marker):
        p = s.mark()
        s.send(line + '\n')
        s.expect(marker, 30, start=p)
        return p

    def snapshot(line, pattern):
        p = command(line, 'hypervisor> ')
        match = re.search(pattern, s.buf[p:])
        if not match:
            raise ValueError(f'{line}: unexpected response {s.buf[p:][-400:]!r}')
        return match.groups()

    def pool(vm):
        return tuple(map(int, snapshot(f'vms2 {vm}', rb'tables=(\d+) pool=(\d+)/')))

    def irq():
        return int(snapshot('vmstat 1', rb'traps: .*? irq=0x([0-9a-fA-F]+)')[0], 16)

    def boot(vm):
        command(f'vmcreate {vm}', f'vm{vm}: CREATED')
        p = command(f'vmrun {vm}', 'Booting Linux on physical CPU')
        s.expect('smp: Brought up 1 node, 2 CPUs', 60, start=p)
        s.expect('probe online', 90, start=p)

    def check(vm, state):
        recipes.attach_vm(s, vm, state, timeout_s=10)
        recipes.escape_pump(s)

    def measure(phase):
        before = irq()
        recipes.attach_vm(s, 2, 'idle', timeout_s=10)
        p = command('m', ' done')
        result = re.search(rb'max_ns=(\d+) done', s.buf[p:])
        if not result:
            raise ValueError('missing wake measurement')
        raw = re.search(rb'samples_ns((?: [0-9]+)+)\r*\n', s.buf[p:])
        samples = sorted(map(int, raw[1].split())) if raw else []
        if len(samples) != 200 or samples[0] < 1000000 or samples[-1] != int(result[1]):
            raise ValueError(f'inconsistent wake samples: count={len(samples)}')
        recipes.escape_pump(s)
        print(f'round={cycle} peer={phase} max_ns={int(result[1])} '
              f'peer_irq_delta={irq() - before} '
              f'p50_ns={samples[99]} p95_ns={samples[189]} p99_ns={samples[197]}', flush=True)

    s.start(b'eshine-os ', retries=1)
    s.expect('hypervisor> ', 10)
    command('vmcreate 0', 'vm0: CREATED')
    command('vmrun 0', 'rtos: up')
    boot(2)
    boot(1)
    baseline = {vm: pool(vm) for vm in (1, 2)}
    for cycle in range(1, rounds + 1):
        check(1, 'idle')
        measure('idle')
        recipes.attach_vm(s, 1, 'idle', timeout_s=10)
        start = command('t\n', ' timer')
        recipes.escape_pump(s)
        measure('timer')
        recipes.attach_vm(s, 1, ' timer', timeout_s=10)
        wakes = re.findall(rb'wakes=(\d+) timer', s.buf[start:])
        if len(wakes) < 2 or int(wakes[-1]) <= int(wakes[0]):
            raise AssertionError(f'timer workload stalled: {wakes}')
        print(f'round={cycle} peer_wakes={int(wakes[-1]) - int(wakes[0])}', flush=True)
        command('b\n', 'busy')
        recipes.escape_pump(s)
        measure('busy')
        check(1, 'busy')
        for vm, state in ((2, 'busy'), (1, 'idle')):
            command(f'vmkill {vm}', 'killed (host authority)')
            tables, used = baseline[vm]
            remaining = pool(3 - vm)
            if not tables or remaining != (baseline[3 - vm][0], used - tables):
                raise AssertionError(f'vm{vm} release: {remaining=} {baseline=}')
            check(3 - vm, state)
            boot(vm)
            restored = pool(vm)
            if restored != baseline[vm]:
                raise AssertionError(f'vm{vm} recreate: {restored=} {baseline=}')
            check(3 - vm, state)
            print(f'round={cycle} rebuilt={vm} peer={state} '
                  f'pool={used}->{remaining[1]}->{restored[1]}', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--rounds', type=int, default=1)
    args = parser.parse_args()
    if args.rounds < 1:
        parser.error('rounds must be positive')
    work = Path(os.getenv('ESHINE_WORK', '.work'))
    work.mkdir(parents=True, exist_ok=True)
    out = Path(tempfile.mkdtemp(dir=work, prefix='dual-'))
    print(f'logs: {out}', flush=True)
    initrd = build_probe(out)
    sock = str(out / 'uart.sock')
    cmd = ['env', 'ESHINE_PROFILE=8c1g', 'ESHINE_INITRAMFS=' + initrd,
           'ESHINE_VM1_INITRAMFS=' + initrd, 'scripts/run_qemu.sh',
           '-monitor', 'none', '-serial', f'unix:{sock},server=on,wait=on']
    with QemuSession(cmd, sock, str(out / 'serial.log')) as session:
        experiment(session, args.rounds)


if __name__ == '__main__':
    main()
