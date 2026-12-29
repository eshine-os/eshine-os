# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Registry, selection, weighted sharding, and ledger invariants (no QEMU)."""

import os
import re
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(
    os.path.abspath(__file__))))

from gatesuite import artifacts, registry, selection  # noqa: E402
from gatesuite.runner import build_groups, shard_groups  # noqa: E402

ID_RE = re.compile(r"^\d{2,}\.[a-z][a-z0-9_]*\.[a-z][a-z0-9_]*$")


class RegistryTest(unittest.TestCase):
    def test_validate(self):
        self.assertEqual(registry.validate(), [])

    def test_ids_unique_and_subsystem_format(self):
        gates = registry.collect()
        self.assertGreater(len(gates), 0)
        for idx, (gid, g) in enumerate(gates.items(), 1):
            self.assertEqual(gid, g.id)
            self.assertTrue(ID_RE.match(gid), "bad gate ID %r" % gid)
            self.assertEqual(int(gid.split(".", 1)[0]), idx)
            self.assertTrue(g.name)
        for gid in registry.RETIRED:
            self.assertNotIn(gid, gates)

    def test_counts(self):
        green = selection.select(suite="green").gates
        smoke = selection.select(suite="smoke").gates
        heavy = selection.select(suite="heavy").gates
        self.assertEqual(len(green), 72)
        self.assertEqual([g.id for g in green[-3:]], [
            "72.linux.full_userland", "73.linux.dual_boot", "74.rt.dual_domain"])
        self.assertEqual(selection.select(suite="8c4g").gates, green[-3:])
        self.assertEqual(len(smoke), 4)
        self.assertEqual(len(heavy), 2)

    def test_smoke_selection(self):
        sel = selection.select(suite="smoke")
        self.assertEqual(
            [g.id for g in sel.gates],
            ["01.host.boot", "02.host.mmu",
             "05.host.vm_lifecycle_gate", "06.rtos.boot"],
        )

    def test_shared_boot_batches(self):
        gates = registry.collect()
        for key, ids in registry.BATCHES.items():
            self.assertLessEqual(len(ids), registry.BATCH_SIZE)
            for gid in ids:
                g = gates[gid]
                self.assertEqual(g.batch, key)
                self.assertIn(g.fixture, ("host", "vm0"))
                self.assertIsNone(g.scenario)
                self.assertFalse(g.isolated)
        for gid, g in gates.items():
            if g.isolated:
                self.assertIsNone(
                    g.batch, "isolated gate %s must keep a private boot" % gid)

    def test_weighted_shard_partition_and_balance(self):
        sel = selection.select(suite="green")
        groups = build_groups(sel.gates)

        seen = []
        weights = []
        linux_boots = {
            "52.vm2.linux_boot", "53.vm2.multi_world", "54.net.vm0_vm2_udp"
        }
        for k in range(1, 4):
            sg = shard_groups(groups, k, 3)
            seen.extend(sg)
            weights.append(sum(item[1] for item in sg))
            gate_ids = {item[3].id for item in sg if item[2] == "gate"}
            self.assertLessEqual(
                len(gate_ids & {"73.linux.dual_boot", "74.rt.dual_domain"}), 1)
            self.assertEqual(
                len(gate_ids & linux_boots), 1,
                "shard %d/3 must carry exactly 1 Linux boot: %s" % (k, gate_ids))
        self.assertLessEqual(max(weights) - min(weights), 5,
                             "shard weights imbalanced: %s" % weights)
        self.assertEqual(sorted(seen, key=lambda x: x[0]), groups)

    def test_parse_gate_spec(self):
        all_ids = list(registry.collect().keys())
        matched, unknown = selection.resolve_gate_spec("host", all_ids)
        self.assertEqual(unknown, [])
        self.assertTrue(all(
            gid.split(".", 1)[1].startswith("host.") for gid in matched))
        self.assertEqual(len(matched), 12)

        matched_wc, unknown_wc = selection.resolve_gate_spec(
            "rtos.*,net.vm0_vm2_udp,no.such_gate", all_ids)
        self.assertEqual(unknown_wc, ["no.such_gate"])
        self.assertIn("06.rtos.boot", matched_wc)
        self.assertIn("54.net.vm0_vm2_udp", matched_wc)

        matched_num, unknown_num = selection.resolve_gate_spec(
            "02.host.mmu,1,52-54", all_ids)
        self.assertEqual(unknown_num, [])
        self.assertEqual(
            matched_num,
            ["02.host.mmu", "01.host.boot", "52.vm2.linux_boot",
             "53.vm2.multi_world", "54.net.vm0_vm2_udp"],
        )

    def test_third_party_ledger(self):
        ledger_path = os.path.join(artifacts.REPO, "3rd/LEDGER.md")
        with open(ledger_path, encoding="utf-8") as lf:
            ledger = lf.read()
        for comp in ("musl", "busybox", "cJSON", "zlib"):
            self.assertIn(comp, ledger)
        for tb in ("musl-1.2.5.tar.gz", "cjson-1.7.18-core.tar.gz",
                   "zlib-1.3.1-core.tar.gz"):
            self.assertTrue(
                os.path.exists(os.path.join(artifacts.REPO, "3rd", tb)),
                "missing 3rd tarball %s" % tb)


if __name__ == "__main__":
    unittest.main()
