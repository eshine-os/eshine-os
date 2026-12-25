# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
import re
import sys
from pathlib import Path
sys.path.insert(0, "tools/verify")
from gatesuite.session import QemuSession
from gatesuite.gates.full_linux import boot, shell, running, host
from gatesuite import recipes

run = Path(sys.argv[1])
sock = str(run / "uart")
s = QemuSession(sys.argv[2:] + ["-serial", f"unix:{sock},server=on,wait=on"], sock, str(run / "serial"))


def attach(i, disk=None):
    recipes.attach_vm(s, i, "# ")
    shell(s, f'd=/dev/nvme0n1; grep -Ex "domain{disk or i} *" /sys/class/nvme/nvme0/serial && test ! -e /dev/nvme1')


def count():
    out = shell(s, 'grep nvme /proc/interrupts')
    a, b = re.findall(rb'\d+:\s+(\d+)\s+(\d+)\s+MSI .*Edge +nvme0q0', out)[0]
    return int(a) + int(b)


def prepare(i):
    shell(s, f"echo domain{i} | dd of=/tmp/ref bs=4096 conv=sync")
    shell(s, 'check() { dd if=$d iflag=direct bs=4096 count=1 of=/tmp/got && cmp /tmp/ref /tmp/got; }')
    shell(s, 'rw() { dd if=/tmp/ref of=$d oflag=direct bs=4096 && check; }')


def validate_drain(lines):
    # Only VM1 reads LBA 0x900. Match its CID and backend, since both
    # controllers can reuse the same command identifiers.
    reads = [(n, m[1]) for n, line in enumerate(lines)
             if (m := re.fullmatch(r"pci_nvme_read cid (\d+) nsid 1 nlb 256 count 131072 lba 0x900", line))]
    (start, cid), = reads
    cfg = "pci_cfg_write nvme 00:02.0 "
    mask = lines.index(cfg + "@0x42 <- 0xc000", start)
    done = lines.index(f"pci_nvme_rw_cb cid {cid} blk 'd1'", start)
    off = lines.index(cfg + "@0x4 <- 0x0", mask)
    flr = lines.index(cfg + "@0x88 <- 0x8000", off)
    assert mask < done < off < flr, (mask, done, off, flr)
    assert any(x.startswith("pci_nvme_mmio_stopped ") for x in lines[mask:off])
    assert lines[flr + 1].startswith("pci_nvme_pci_reset ")
    enable = lines.index(cfg + "@0x4 <- 0x6", flr)
    assert any(" sid=0x10 " in x for x in lines[start:mask])
    assert any("requester_id 0x18" in x for x in lines[flr:enable])
    assert not any("requester_id 0x10" in x for x in lines[mask:enable])
    assert not any(" sid=0x10 " in x or "blk 'd1'" in x for x in lines[off:enable])
    print("VM1 read CID", cid, "submit/mask/callback/BME off/FLR", start, mask, done, off, flr)


def validate():
    assert s.buf.count(b"SMMU fault SID/IOVA ") == 2
    for pair in (b"10/00000000c0030ffc", b"18/0000000080030ffc"):
        assert pair in s.buf
    assert not re.search(rb"IO FAIL|I/O error|controller is down|nobody cared", s.buf)
    resets = 0
    seen = {n: [] for n in range(4, 9)}
    translated = set()
    lines = (run / "trace").read_text().splitlines()
    validate_drain(lines)
    for line in lines:
        if line.startswith("pci_nvme_pci_reset "):
            resets += 1
        if line.startswith("gicv3_its_translation_write "):
            event, sid = re.search(r"data (\w+) .*requester_id (\w+)", line).groups()
            slot = {"0x10": 0, "0x18": 1}[sid] ^ int(resets == 8)
            assert event == hex(80 + slot), line
            seen[resets].append(sid)
        if line.startswith("smmuv3_translate_success "):
            sid, ipa, pa = (int(x, 16) for x in re.search(
                r"sid=(\w+) iova=(\w+) translated=(\w+) .*stage=2$", line).groups())
            base = {16: 0x80000000, 24: 0xc0000000}[sid]
            if resets == 8:
                base ^= 0x40000000
            if ipa == 0x8090040:
                assert pa == ipa
            else:
                assert 0x40000000 <= ipa < 0x80000000
                assert pa == base + ipa - 0x40000000
                if resets >= 4:
                    translated.add((resets == 8, sid))
    assert translated == {(swap, sid) for swap in (False, True) for sid in (16, 24)}
    # Both controllers boot, then B brackets A's I/O. Following A's
    # FLR, B must progress before A's first new interrupt.
    # Two power-on resets, two probe resets, PSCI reboot, host kill and both releases.
    assert resets == 8
    assert "0x10" not in seen[7]
    assert set(seen[8]) == {"0x10", "0x18"}
    print("ITS events after swap", len(seen[8]))
    assert re.search("BA+B", "".join("A" if x == "0x10" else "B" for x in seen[4]))
    for epoch in (5, 6):
        assert seen[epoch].index("0x10") > 0
    for i in (1, 2):
        with (run / f"d{i}").open("rb") as disk:
            assert disk.read(4096) == f"domain{3-i}\n".encode().ljust(4096, b"\0")
    print("ITS events before/after VM1 FLR", len(seen[4]), len(seen[5]), len(seen[6]))


def reassign():
    denied = "denied: both Linux slots"
    host(s, "ioswap", denied)
    for vm in (1, 2):
        assert b"IO FLR complete" in host(s, f"vmkill {vm}", "killed (host authority)")
        if vm == 1:
            host(s, "ioswap", denied)
    host(s, "ioswap", "NVMe assignments swapped")
    idle = {}
    for vm in (1, 2):
        host(s, f"vmcreate {vm}", f"vm{vm}: CREATED")
        host(s, f"vmrun {vm}", "Linux userland ready")
        attach(vm, 3 - vm)
        prepare(3 - vm)
        shell(s, "check")
        idle[vm] = count()
        recipes.escape_pump(s)
    for vm in (1, 2):
        attach(vm, 3 - vm)
        assert count() == idle[vm]
        prepare(vm)
        shell(s, "rw")
        new = count()
        assert new > idle[vm]
        idle[vm] = new
        recipes.escape_pump(s)
        peer = 3 - vm
        attach(peer, vm)
        assert count() == idle[peer], "peer received reassigned interrupt"
        recipes.escape_pump(s)


if not __debug__:
    raise RuntimeError("Assertions required")
try:
    s.start(b"hypervisor> ", retries=1)
    boot(s)
    attach(1)
    idle = count()
    recipes.escape_pump(s)
    attach(2)
    prepare(2)
    first = count()
    shell(s, '(while test ! -f /tmp/end; do rw || exit 1; done) >/dev/null 2>&1 & job=$!; kill -0 $job')
    recipes.escape_pump(s)
    attach(1)
    prepare(1)
    before = count()
    assert before == idle, "VM1 received interrupts during VM2-only workload"
    shell(s, 'rw')
    active = count()
    assert active > before
    recipes.escape_pump(s)
    attach(2)
    during = count()
    assert during > first
    shell(s, 'kill -0 $job')
    recipes.escape_pump(s)
    attach(1)
    assert count() == active
    pos = s.mark()
    s.send_guest('reboot -f\n')
    for marker in ('vm1: system reset (psci)', 'IO FLR complete', 'Linux userland ready'):
        s.expect(marker, 90, start=pos)
    attach(1)
    prepare(1)
    shell(s, 'check && rw')
    # Consume VM1's read budget, then leave the second direct read outstanding.
    shell(s, 'read128() { dd if=$d of=/dev/null iflag=direct bs=131072 count=1 skip=$1; }')
    shell(s, 'pending() { read128 8 || return 1; read128 9 >/dev/null 2>&1 & pid=$!; '
             'while read r w </sys/block/nvme0n1/inflight && test "$r" = 0; do kill -0 $pid || break; done; test "$r" -gt 0; }; pending')
    recipes.escape_pump(s)
    out = host(s, 'vmkill 1', 'killed (host authority)')
    assert b'IO FLR complete' in out
    attach(2)
    stopped = count()
    shell(s, 'kill -0 $job')
    recipes.escape_pump(s)
    host(s, 'vmcreate 1', 'vm1: CREATED')
    host(s, 'vmrun 1', 'Linux userland ready')
    attach(1)
    prepare(1)
    shell(s, 'check && rw')
    recipes.escape_pump(s)
    attach(2)
    shell(s, 'touch /tmp/end && wait $job && check')
    after = count()
    assert after > stopped > during
    print("VM2 MSI", first, during, after)
    recipes.escape_pump(s)
    attach(1)
    shell(s, 'rw')
    recipes.escape_pump(s)
    attach(2)
    assert count() == after, "VM2 received interrupts during VM1-only workload"
    recipes.escape_pump(s)
    running(s)
    reassign()
    running(s)
finally:
    s.close()
validate()
print("RESULT PASS dual Linux NVMe DMA/ITS and VM1 reboot and in-flight stop and cross-domain swap")
