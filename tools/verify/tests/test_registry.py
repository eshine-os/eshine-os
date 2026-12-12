# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 Julian Chu
"""Registry, selection, weighted sharding, and ledger invariants (no QEMU)."""

import os
import re
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(
    os.path.abspath(__file__))))

from gatesuite import artifacts, fixtures, registry, selection  # noqa: E402
from gatesuite.runner import shard_groups  # noqa: E402

ID_RE = re.compile(r"^[a-z][a-z0-9_]*\.[a-z][a-z0-9_]*$")


class RegistryTest(unittest.TestCase):
    def test_validate(self):
        self.assertEqual(registry.validate(), [])

    def test_ids_unique_and_subsystem_format(self):
        gates = registry.collect()
        self.assertGreater(len(gates), 0)
        for gid, g in gates.items():
            self.assertEqual(gid, g.id)
            self.assertTrue(ID_RE.match(gid), "bad gate ID %r" % gid)
            self.assertTrue(g.name)
        for gid in registry.RETIRED:
            self.assertNotIn(gid, gates)

    def test_counts(self):
        green = selection.select(suite="green").gates
        smoke = selection.select(suite="smoke").gates
        heavy = selection.select(suite="heavy").gates
        self.assertEqual(len(green), 54)
        self.assertEqual(len(smoke), 4)
        self.assertEqual(len(heavy), 2)

    def test_smoke_selection(self):
        sel = selection.select(suite="smoke")
        self.assertEqual(
            [g.id for g in sel.gates],
            ["host.boot", "host.mmu", "host.vm_lifecycle_gate", "rtos.boot"],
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
        order_map = {g.id: idx for idx, g in enumerate(sel.gates)}
        groups = []
        scen, bat = {}, {}
        for g in sel.gates:
            if g.scenario:
                scen.setdefault(g.scenario, []).append(g)
            elif g.batch:
                bat.setdefault(g.batch, []).append(g)
            else:
                w = fixtures.fixture_weight(g.fixture) + g.weight
                groups.append((order_map[g.id], w, "gate", g))
        for k, gs in scen.items():
            sc = registry.SCENARIOS[k]
            w = (fixtures.fixture_weight(sc.fixture)
                 + sum(2 + g.weight for g in gs))
            groups.append((min(order_map[g.id] for g in gs), w,
                           "scenario", (k, gs)))
        for k, gs in bat.items():
            w = (fixtures.fixture_weight(gs[0].fixture)
                 + sum(2 + g.weight for g in gs))
            groups.append((min(order_map[g.id] for g in gs), w,
                           "batch", (k, gs)))
        groups.sort(key=lambda x: x[0])

        seen = []
        linux_boots = {"vm2.linux_boot", "vm2.multi_world", "net.vm0_vm2_udp"}
        for k in range(1, 4):
            sg = shard_groups(groups, k, 3)
            seen.extend(sg)
            gate_ids = {item[3].id for item in sg if item[2] == "gate"}
            self.assertEqual(
                len(gate_ids & linux_boots), 1,
                "shard %d/3 must carry exactly 1 Linux boot: %s" % (k, gate_ids))
        self.assertEqual(sorted(seen, key=lambda x: x[0]), groups)

    def test_parse_gate_spec(self):
        all_ids = list(registry.collect().keys())
        matched, unknown = selection.resolve_gate_spec("host", all_ids)
        self.assertEqual(unknown, [])
        self.assertTrue(all(gid.startswith("host.") for gid in matched))
        self.assertEqual(len(matched), 5)

        matched_wc, unknown_wc = selection.resolve_gate_spec(
            "rtos.*,net.vm0_vm2_udp,no.such_gate", all_ids)
        self.assertEqual(unknown_wc, ["no.such_gate"])
        self.assertIn("rtos.boot", matched_wc)
        self.assertIn("net.vm0_vm2_udp", matched_wc)

    def test_third_party_ledger(self):
        ledger_path = os.path.join(artifacts.REPO, "3rd/LEDGER.md")
        with open(ledger_path, encoding="utf-8") as lf:
            ledger = lf.read()
        for comp in ("musl", "busybox", "cJSON", "zlib"):
            self.assertIn(comp, ledger)
        for tb in ("musl-1.2.5.tar.gz", "cjson-1.7.18.tar.gz",
                   "zlib-1.3.1.tar.gz"):
            self.assertTrue(
                os.path.exists(os.path.join(artifacts.REPO, "3rd", tb)),
                "missing 3rd tarball %s" % tb)


if __name__ == "__main__":
    unittest.main()
