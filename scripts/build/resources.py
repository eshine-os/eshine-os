# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Compile the selected resource profile. No target-side parser."""

import argparse
import hashlib
import json
import re
from pathlib import Path
from tempfile import NamedTemporaryFile
from typing import NamedTuple

MIB = 1 << 20
EL2_VA_LIMIT = 1 << 39
EL2_DEFAULT = (0x40200000, 8 * MIB)  # Includes the persistent last page.
RAM_512M = (0x40000000, 512 * MIB)
RAM_8G = (0x40000000, 8192 * MIB)
XVM_DEFAULT = (0x52000000, 2 * MIB)
XVM_HIGH = (0x102000000, 2 * MIB)
BOOT_CPU = 0
SEC_STACK_SIZE = 4096
FRAME_MS = 100
INITRD = (0x4000000, 8 * MIB)  # Linux offset, reserved size
BOOT_SP_OFF = 2 * MIB
DTB_LIMIT = 0x10000


class Guest(NamedTuple):
    pa: int
    size: int
    pin: tuple
    budget_ms: int
    entry: int
    dtb: int
    eligible: bool
    allow: bool
    vnet: bool


class Profile(NamedTuple):
    affinity: tuple
    frames: int
    ram: tuple
    el2: tuple
    xvm: tuple
    guests: tuple
    ipa_bits: int
    # Empty selects VM-wide Legacy FRT. None reserves an exclusive CPU.
    vcpu_ms: tuple = ()
    initrd: tuple = INITRD
    linux_source: int = 0  # Optional pristine Image/initrd outside guest RAM


# Tuple index is the VM ID. Entry and DTB offsets are relative to guest RAM.
GUESTS_DEFAULT = (
    Guest(0x50000000, 16 * MIB, (0, 3), 50, 0, 0xf00000, True, True, True),
    Guest(0x51000000, 16 * MIB, (0,), 40, 0, 0xf00000, True, True, False),
    Guest(0x58000000, 128 * MIB, (1, 2), 90, 0x80000, 0x7f00000, False, False, True),
)

GUESTS_HIGH_PA = (
    Guest(0x50000000, 16 * MIB, (0, 3), 50, 0, 0xf00000, True, True, True),
    Guest(0x100000000, 16 * MIB, (0,), 40, 0, 0xf00000, True, True, False),
    Guest(0x108000000, 128 * MIB, (1, 2), 90, 0x80000, 0x7f00000, False, False, True),
)

PROFILES = {
    ("qemu_virt", "4c"): Profile(
        tuple(range(4)), 4, RAM_512M, EL2_DEFAULT, XVM_DEFAULT, GUESTS_DEFAULT, 32),
    ("qemu_virt", "8c"): Profile(
        tuple(range(8)), 8, RAM_512M, EL2_DEFAULT, XVM_DEFAULT, GUESTS_DEFAULT, 32),
    ("qemu_virt", "8c1g"): Profile(
        tuple(range(8)), 8, (0x40000000, 1024 * MIB), EL2_DEFAULT, XVM_DEFAULT,
        (GUESTS_DEFAULT[0], GUESTS_DEFAULT[2]._replace(pa=0x60000000, entry=0, pin=(4, 5), vnet=False),
         GUESTS_DEFAULT[2]._replace(entry=0)), 32, ((50, None), (None, None), (None, None)),
        linux_source=0x68000000),
    ("qemu_virt", "8c4g"): Profile(
        tuple(range(8)), 8, (0x40000000, 4096 * MIB), EL2_DEFAULT, XVM_DEFAULT,
        (GUESTS_DEFAULT[0],
         Guest(0x80000000, 1024 * MIB, (4, 5), 90, 0, 1023 * MIB, False, False, False),
         Guest(0xc0000000, 1024 * MIB, (1, 2), 90, 0, 1023 * MIB, False, False, True)),
        32, ((50, None), (None, None), (None, None)),
        initrd=(64 * MIB, 64 * MIB), linux_source=0x60000000),
    ("qemu_virt", "12c8g"): Profile(
        tuple(range(12)), 12, RAM_8G, EL2_DEFAULT, XVM_HIGH, GUESTS_HIGH_PA, 36,
        ((50, None), (40,), (90, 90))),
    ("rk3588", "4c"): Profile(
        (0, 0x100, 0x200, 0x300), 8, RAM_512M, EL2_DEFAULT, XVM_DEFAULT, GUESTS_DEFAULT, 32),
}


def constants(path, prefix):
    source = (Path(__file__).resolve().parents[2] / path).read_text()
    return {name: int(value, 0) for name, value in re.findall(
        rf"^#define +{prefix}(\w+) +(0x[0-9a-fA-F]+|[0-9]+)UL\b", source, re.M)}


def validate(board, profile, spec, online, ipa):
    def require(ok, detail):
        if not ok:
            raise ValueError(f"{board}/{profile}: {detail}")

    m = re.fullmatch(r"(\d+)c(?:\d+g)?", profile)
    require(m is not None, f"invalid profile name {profile}")
    capacity = len(online)
    require(capacity == int(m.group(1)), f"invalid CPU count {capacity}")
    require(BOOT_CPU in online and BOOT_CPU == 0, "timer and shell require logical CPU0")
    require(len(spec.affinity) == len(set(spec.affinity)) == capacity
            and all(a & ~0xff00ffffff == 0 for a in spec.affinity),
            f"invalid MPIDR affinity table {spec.affinity}")
    require(len(online) <= spec.frames, "insufficient GICR frames")
    require(len(spec.guests) == 3 and FRAME_MS == 100, "expected three domains and 100 ms frame")
    ram_base, ram_size = spec.ram
    require(ram_size > 0 and not (ram_base % (2 * MIB) or ram_size % (2 * MIB))
            and ram_base + ram_size <= EL2_VA_LIMIT,
            f"unsupported RAM window {spec.ram}")
    require(32 <= spec.ipa_bits <= 39, f"unsupported guest IPA width {spec.ipa_bits}")
    ipa_limit = 1 << spec.ipa_bits
    regions = {"EL2": spec.el2}
    owners = {}
    for i, g in enumerate(spec.guests):
        name = f"VM{i}"
        require(1 <= len(g.pin) <= 2 and len(set(g.pin)) == len(g.pin)
                and set(g.pin) <= set(online), f"{name} invalid binding {g.pin}")
        for cpu in g.pin:
            owners.setdefault(cpu, []).append(i)
        require(0 < g.budget_ms <= FRAME_MS and g.budget_ms % 10 == 0,
                f"{name} budget {g.budget_ms} must fit whole 10 ms ticks")
        require(0 <= g.entry < g.dtb <= g.size - DTB_LIMIT
                and g.entry % 4 == 0 and g.dtb % 4096 == 0,
                f"{name} entry/DTB outside aligned RAM layout: {g}")
        require(g.eligible == (i == 0 or (i == 1 and not spec.linux_source)) and g.allow == g.eligible,
                f"{name} incompatible shared memory ACL")
        require(g.vnet == (i in (0, 2)), f"{name} network slot mismatch")
        require(BOOT_SP_OFF < g.dtb and ipa["RAM_IPA"] + g.size <= ipa_limit,
                f"{name} invalid boot SP or IPA window")
        require(i == 2 or (i == 1 and spec.linux_source) or g.entry == 0, f"{name} raw image must start at RAM base")
        regions[name] = (g.pa, g.size)
    for cpu, ids in owners.items():
        require(len(ids) == 1 or (cpu == 0 and ids == [0, 1]),
                f"CPU{cpu} sharing conflict {ids}")
    if spec.vcpu_ms:
        require(len(spec.vcpu_ms) == len(spec.guests), "missing VM policy")
        totals = {}
        for g, row in zip(spec.guests, spec.vcpu_ms):
            require(len(row) == len(g.pin), "missing vCPU policy")
            for cpu, ms in zip(g.pin, row):
                if ms is None:
                    require(cpu != BOOT_CPU and len(owners[cpu]) == 1,
                            f"CPU{cpu} cannot be dedicated")
                    continue
                require(type(ms) is int and 0 < ms <= FRAME_MS and ms % 10 == 0,
                        f"CPU{cpu} invalid vCPU budget {ms}")
                totals[cpu] = totals.get(cpu, 0) + ms
                require(totals[cpu] <= FRAME_MS, f"CPU{cpu} overcommitted")
    offset, length = spec.initrd
    require(spec.guests[2].entry < offset and length > 0 and offset + length <= spec.guests[2].dtb,
            f"VM2 initrd {spec.initrd} must fit between Image and DTB")
    if spec.linux_source:
        require(spec.guests[1].entry == spec.guests[2].entry and
                offset + length <= spec.guests[1].dtb, "incompatible Linux slots")
        regions["Linux source"] = (spec.linux_source, 2 * (offset + length))
    regions["XVM"] = spec.xvm
    previous, end = "RAM start", ram_base
    for name, (pa, size) in sorted(regions.items(), key=lambda item: item[1]):
        require(size > 0 and not (pa % (2 * MIB) or size % (2 * MIB))
                and pa + size <= ram_base + ram_size, f"{name} invalid range {pa:#x}+{size:#x}")
        require(pa >= end, f"{name} at {pa:#x} overlaps {previous} ending at {end:#x}")
        previous, end = name, pa + size


def header(spec, online):
    capacity = len(online)
    lines = ["/* Generated by scripts/build/resources.py */", "#pragma once"]

    def define(key, value):
        lines.append(f"#define {key} {value}")

    define("PLAT_BOOT_SP_OFF", hex(BOOT_SP_OFF) + "UL")
    define("PLAT_HOST_CPUS", capacity)
    bindings = ", ".join(f"vm{i}=" + "/".join(map(str, g.pin))
                         for i, g in enumerate(spec.guests))
    define("PLAT_SMP_SUMMARY", f'"{capacity} pCPUs (host={BOOT_CPU}, {bindings})"')
    assigned = {cpu for g in spec.guests for cpu in g.pin}
    define("PLAT_GUEST_CPU_MASK", hex(sum(1 << cpu for cpu in assigned)))
    define("PLAT_BOOT_CPU", BOOT_CPU)
    define("PLAT_ONLINE_MASK", hex(sum(1 << cpu for cpu in online)))
    define("PLAT_MPIDRS", ", ".join(map(hex, spec.affinity)))
    define("PLAT_GICR_FRAMES", spec.frames)
    define("PLAT_SEC_STACK_SIZE", SEC_STACK_SIZE)
    define("PLAT_RAM_BASE", hex(spec.ram[0]) + "UL")
    define("PLAT_RAM_SIZE", hex(spec.ram[1]) + "UL")
    define("PLAT_EL2_MAP_SIZE", hex(spec.el2[1]) + "UL")
    define("PLAT_GUEST_IPA_BITS", f"{spec.ipa_bits}U")
    define("PLAT_GUEST_RAM_IPA_LIMIT", hex(1 << spec.ipa_bits) + "UL")
    define("PLAT_XVM_SHM_PA", hex(spec.xvm[0]) + "UL")
    define("PLAT_XVM_SHM_SIZE", hex(spec.xvm[1]) + "UL")
    define("PLAT_FRAME_MS", f"{FRAME_MS}UL")
    define("PLAT_DTB_LIMIT", hex(DTB_LIMIT) + "UL")
    define("PLAT_LINUX_SOURCE", hex(spec.linux_source) + "UL")
    define("PLAT_LINUX_BYTES", hex(sum(spec.initrd)) + "UL")
    define("PLAT_PER_VCPU", int(bool(spec.vcpu_ms)))
    rows = spec.vcpu_ms or tuple((g.budget_ms,) for g in spec.guests)
    values = ["{ " + ", ".join(str(ms or 0) for ms in row) + " }" for row in rows]
    define("PLAT_SCHED_MS", "{ " + ", ".join(values) + " }")
    shares = []
    for i, g in enumerate(spec.guests):
        vm = f"VM{i}_"
        define("PLAT_" + vm + "RAM_PA", hex(g.pa) + "UL")
        define("PLAT_" + vm + "RAM_SIZE", hex(g.size) + "UL")
        shares.append(f"{g.budget_ms * 100 // FRAME_MS}U")
    define("PLAT_VM_BUDGET_PCT", "{ " + ", ".join(shares) + " }")
    return "\n".join(lines) + "\n"


def domains(spec):
    lines = ["/* Generated domain constants for vm_cfg.c */"]
    for i, g in enumerate(spec.guests):
        fields = dict(RAM_IPA="PLAT_GUEST_RAM_IPA", RAM_PA=f"PLAT_VM{i}_RAM_PA",
                      RAM_SIZE=f"PLAT_VM{i}_RAM_SIZE",
                      ENTRY=f"(PLAT_GUEST_RAM_IPA + {g.entry:#x}UL)",
                      NVCPU=len(g.pin), CPU0=g.pin[0], CPU1=(g.pin + (0,))[1],
                      CPU_MASK=sum(1 << cpu for cpu in g.pin),
                      DTB_OFF=hex(g.dtb) + "UL", XVM_ELIGIBLE=int(g.eligible),
                      XVM_DEFAULT_ALLOW=int(g.allow), HAS_VNET=int(g.vnet))
        for key, value in fields.items():
            literal = f"{value}U" if isinstance(value, int) else value
            lines.append(f"#define VM{i}_{key} {literal}")
    return "\n".join(lines) + "\n"


def write(path, content):
    if path.exists() and path.read_text() == content:
        return
    with NamedTemporaryFile(mode="w", dir=path.parent, delete=False) as tmp:
        tmp.write(content)
    Path(tmp.name).replace(path)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("board", choices=("qemu_virt", "rk3588"))
    parser.add_argument("--profile")
    parser.add_argument("out", type=Path)
    args = parser.parse_args()
    if args.profile is None:
        args.profile = "8c4g" if args.board == "qemu_virt" else "4c"
    ipa = constants("guest/include/ipa.h", "PLAT_GUEST_")
    irq = constants("hypervisor/drivers/include/gicv3.h", "GIC_SPI_")
    spec = PROFILES.get((args.board, args.profile))
    if spec is None:
        parser.error(f"unsupported topology {args.board}/{args.profile}")
    capacity = len(spec.affinity)
    online = tuple(range(capacity))
    validate(args.board, args.profile, spec, online, ipa)
    base = ipa["RAM_IPA"]
    layout = dict(EL2_PA=spec.el2[0], EL2_MAP_SIZE=spec.el2[1],
                  EL2_RECORD=sum(spec.el2) - 4096, GUEST_IPA=base,
                  EL2_SEC_STACK_BYTES=(capacity - 1) * SEC_STACK_SIZE,
                  BOOT_SP=base + BOOT_SP_OFF, VM0_RECORD=base + BOOT_SP_OFF - 4096,
                  VM0_DTB=base + spec.guests[0].dtb, VM1_DTB=base + spec.guests[1].dtb)
    loads = [hex(g.pa + g.entry) for g in spec.guests] + [hex(spec.guests[2].pa + spec.initrd[0])]
    limits = [spec.guests[0].dtb, spec.guests[1].dtb, spec.initrd[0] - spec.guests[2].entry, spec.initrd[1]]
    if spec.linux_source:
        loads = loads[:1]
        for i in (1, 2):
            source = spec.linux_source + (i - 1) * sum(spec.initrd)
            loads.extend([hex(source + spec.guests[i].entry), hex(source + spec.initrd[0])])
        limits = limits[:1] + limits[2:] * 2
    report = dict(board=args.board, profile=args.profile, capacity=capacity, online=online,
                  boot_cpu=BOOT_CPU, affinity=spec.affinity,
                  gicr_frames=spec.frames, secondary_stack_size=SEC_STACK_SIZE,
                  ram=spec.ram, el2=spec.el2, xvm=spec.xvm, ipa_bits=spec.ipa_bits,
                  frame_ms=FRAME_MS, vcpu_ms=spec.vcpu_ms, dtb_limit=DTB_LIMIT,
                  ipa=ipa, intid=irq, layout=layout, load_pa=loads, load_limit=limits,
                  guests=[g._asdict() for g in spec.guests], initrd=spec.initrd,
                  checks="topology, sharing, budgets, PA, offsets, ACL, vnet passed")
    args.out.mkdir(parents=True, exist_ok=True)
    if args.board == "qemu_virt":
        if spec.linux_source:
            for vm, template in ((1, "eshine-linux-vm1"), (2, "eshine-linux")):
                write(args.out / f"linux{vm}.dts",
                      f'/include/ "{template}.dts"\n'
                      f'/ {{ memory@{base:x} {{ reg = <0 {base:#x} 0 {spec.guests[vm].size:#x}>; }};\n'
                      f'    chosen {{ linux,initrd-start = <0 {base + spec.initrd[0]:#x}>;\n'
                      f'             linux,initrd-end = <0 {base + sum(spec.initrd):#x}>; }}; }};\n')
        machine = ["-cpu", "cortex-a57", "-m", str(spec.ram[1] // MIB), "-smp", str(len(online))]
        report.update(machine=machine)
        target, boot = "qemu.args", " ".join(machine)
    else:
        target, boot = "rk3588.args", hex(spec.el2[0])
    write(args.out / target, f"{boot}\n" + " ".join(loads) + "\n" +
          " ".join(map(str, limits)) + "\n")
    report["config_id"] = hashlib.sha256(json.dumps(report, sort_keys=True).encode()).hexdigest()
    write(args.out / "layout.ld", "".join(f"{k} = {v:#x};\n" for k, v in layout.items()))
    write(args.out / "resources.h", header(spec, online))
    write(args.out / "domains.h", domains(spec))
    write(args.out / "report.json", json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
