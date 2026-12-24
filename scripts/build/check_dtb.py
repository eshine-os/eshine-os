# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Check compiled guest properties, including builds using prebuilt blobs."""

import json
from pathlib import Path
from struct import unpack_from
import sys


def properties(blob, limit):
    magic, size, pos, strings = unpack_from(">4I", blob)
    if magic != 0xd00dfeed or size != len(blob) or size > limit:
        raise ValueError(f"invalid DTB header or size {len(blob)} (limit {limit})")
    nodes, stack = {}, []
    while pos < strings:
        token, = unpack_from(">I", blob, pos)
        pos += 4
        if token == 1:  # FDT_BEGIN_NODE
            end = blob.index(0, pos)
            stack.append(blob[pos:end].decode())
            nodes["/".join(stack)] = {}
            pos = (end + 4) & ~3
        elif token == 2:
            stack.pop()
        elif token == 3:  # FDT_PROP
            length, off = unpack_from(">II", blob, pos)
            pos += 8
            key = blob[strings + off:blob.index(0, strings + off)].decode()
            nodes["/".join(stack)][key] = blob[pos:pos + length]
            pos = (pos + length + 3) & ~3
        elif token == 9 and not stack:
            return nodes
        elif token != 4:  # FDT_NOP
            break
    raise ValueError("invalid DTB structure")


def check(cfg, name, blob):
    vm = ("eshine-vm.dtb", "eshine-vm1.dtb", "eshine-linux.dtb").index(name)
    guest = cfg["guests"][vm]
    ipa, irq = cfg["ipa"], cfg["intid"]
    nodes = properties(blob, cfg["dtb_limit"])

    def expect(path, key, *cells):
        actual = nodes[path].get(key, b"")
        if actual != b"".join(n.to_bytes(4, "big") for n in cells):
            raise ValueError(f"{name} {path} {key}: {actual.hex()} expected {cells}")

    cpus = len(guest["pin"])
    if {p for p in nodes if p.startswith("/cpus/cpu@")} != {
            f"/cpus/cpu@{i}" for i in range(cpus)}:
        raise ValueError(f"{name} expected {cpus} vCPUs")
    for i in range(cpus):
        expect(f"/cpus/cpu@{i}", "reg", i)
    base = ipa["RAM_IPA"]
    expect(f"/memory@{base:x}", "reg", 0, base, 0, guest["size"])
    gic = ipa["GICD_IPA"]
    expect(f"/intc@{gic:x}", "reg", 0, gic, 0, 0x10000, 0, ipa["GICR_IPA"], 0, cpus * 0x20000)
    uart = ipa["UART_IPA"]
    expect(f"/pl011@{uart:x}", "reg", 0, uart, 0, 4096)
    expect(f"/pl011@{uart:x}", "interrupts", 0, irq["UART"] - 32, 4)
    slots = [ipa["VIRTIO_BLK_IPA"]]
    if vm == 2:
        offset, size = cfg["initrd"]
        expect("/chosen", "linux,initrd-start", 0, base + offset)
        expect("/chosen", "linux,initrd-end", 0, base + offset + size)
        net = ipa["VIRTIO_NET_IPA"]
        slots += [net, net + 4096, ipa["VIRTIO_RNG_IPA"], ipa["VIRTIO_CON_IPA"],
                  ipa["VIRTIO_VSOCK_IPA"]]
    devices = {int(p.split("@")[1], 16): p for p in nodes if p.startswith("/virtio_")}
    if set(devices) != set(slots):
        raise ValueError(f"{name} VirtIO slots {devices} expected {slots}")
    for addr, key in zip(slots, ("VIRTIO", "VNET", "EXT", "VRNG", "VCON", "VSOCK")):
        expect(devices[addr], "reg", 0, addr, 0, 0x200)
        expect(devices[addr], "interrupts", 0, irq[key] - 32, 4)


if __name__ == "__main__":
    check(json.loads(Path(sys.argv[1]).read_text()), sys.argv[2], Path(sys.argv[3]).read_bytes())
