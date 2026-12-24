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

    def boot(vm):
        command(f'vmcreate {vm}', f'vm{vm}: CREATED')
        p = command(f'vmrun {vm}', 'Booting Linux on physical CPU')
        s.expect('smp: Brought up 1 node, 2 CPUs', 60, start=p)
        s.expect('probe online', 90, start=p)

    def check(vm, state):
        recipes.attach_vm(s, vm, state, timeout_s=10)
        recipes.escape_pump(s)

    def measure(phase):
        recipes.attach_vm(s, 2, 'idle', timeout_s=10)
        p = command('m', ' done')
        result = re.search(rb'max_ns=(\d+) done', s.buf[p:])
        if not result:
            raise ValueError('missing wake measurement')
        print(f'round={cycle} peer={phase} max_ns={int(result[1])}', flush=True)
        recipes.escape_pump(s)

    s.start(b'eshine-os ', retries=1)
    s.expect('hypervisor> ', 10)
    command('vmcreate 0', 'vm0: CREATED')
    command('vmrun 0', 'rtos: up')
    boot(2)
    boot(1)
    for cycle in range(1, rounds + 1):
        check(1, 'idle')
        measure('idle')
        recipes.attach_vm(s, 1, 'idle', timeout_s=10)
        command('b\n', 'busy')
        recipes.escape_pump(s)
        measure('busy')
        check(1, 'busy')
        for vm, state in ((2, 'busy'), (1, 'idle')):
            command(f'vmkill {vm}', 'killed (host authority)')
            check(3 - vm, state)
            boot(vm)
            check(3 - vm, state)
            print(f'round={cycle} rebuilt={vm} peer={state}', flush=True)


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
