# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Suite / gate selection and quarantine handling."""

from __future__ import annotations

import dataclasses
import fnmatch
import os
import re
from typing import Iterable

from . import registry
from .model import Gate

SUITE_NAMES = ("smoke", "green", "heavy", "all")
QUARANTINE = os.path.join(os.path.dirname(os.path.dirname(
    os.path.abspath(__file__))), "quarantine.txt")


@dataclasses.dataclass
class Selection:
    suite: str
    gates: tuple[Gate, ...]
    partial: bool = False
    unknown: tuple[str, ...] = ()
    quarantined: tuple[str, ...] = ()


def resolve_gate_spec(spec: str,
                      all_ids: Iterable[str]) -> tuple[list[str], list[str]]:
    """Resolve comma-separated gate IDs, numbers/ranges, subsystems, or wildcards."""
    ordered = list(all_ids)
    known = set(ordered)
    selected: list[str] = []
    seen: set[str] = set()
    unknown: list[str] = []
    for raw in spec.split(","):
        tok = raw.strip()
        if not tok:
            continue
        if tok in known:
            matches = [tok]
        elif tok.isdigit():
            num = int(tok)
            matches = [gid for gid in ordered
                       if int(gid.split(".", 1)[0]) == num]
        elif (m := re.fullmatch(r"(\d+)-(\d+)", tok)):
            lo, hi = int(m.group(1)), int(m.group(2))
            if lo <= hi:
                matches = [gid for gid in ordered
                           if lo <= int(gid.split(".", 1)[0]) <= hi]
            else:
                matches = []
        elif "*" in tok or "?" in tok:
            matches = [gid for gid in ordered
                       if fnmatch.fnmatchcase(gid, tok)
                       or fnmatch.fnmatchcase(gid.split(".", 1)[1], tok)]
        elif "." in tok:
            matches = [gid for gid in ordered
                       if gid.split(".", 1)[1] == tok]
        else:
            prefix = tok + "."
            matches = [gid for gid in ordered
                       if gid.split(".", 1)[1].startswith(prefix)]
        if not matches:
            unknown.append(tok)
            continue
        for gid in matches:
            if gid not in seen:
                seen.add(gid)
                selected.append(gid)
    return selected, unknown


def load_quarantine(path: str = QUARANTINE) -> dict[str, str]:
    """Parse `<gate-id> classification reason review-by` lines; comments ignored."""
    out: dict[str, str] = {}
    if not os.path.exists(path):
        return out
    with open(path, encoding="utf-8") as f:
        for raw in f:
            line = raw.strip()
            if not line or line.startswith("#"):
                continue
            parts = line.split(None, 1)
            gid = parts[0]
            out[gid] = parts[1] if len(parts) > 1 else "quarantined"
    return out


def select(*, suite: str = "all", gates: str | None = None,
           fixtures: list[str] | None = None,
           include_retired: bool = False,
           quarantine_path: str = QUARANTINE) -> Selection:
    all_gates = registry.collect()
    quarantined = load_quarantine(quarantine_path)

    qids: set[str] = set() if suite == "all" else set(quarantined)
    chosen: list[Gate] = []
    unknown: list[str] = []
    want_ids: set[str] | None = None
    if gates:
        matched, unknown = resolve_gate_spec(gates, all_gates.keys())
        want_ids = set(matched)
        for tok in list(unknown):
            if tok in registry.RETIRED:
                unknown.remove(tok)
    for gid, g in all_gates.items():
        if g.status == "retired" and not include_retired:
            continue
        if want_ids is not None and gid not in want_ids:
            continue
        if want_ids is None and gid in qids:
            continue
        if want_ids is None:
            if suite == "all":
                ok = True
            elif suite == "green":
                ok = g.status == "active" and "green" in g.suites
            else:
                ok = g.selected_by(suite)
            if not ok:
                continue
        chosen.append(g)
    if fixtures:
        keep = set(fixtures)
        chosen = [g for g in chosen
                  if (g.fixture in keep
                      or (g.scenario and registry.SCENARIOS.get(
                          g.scenario) and
                          registry.SCENARIOS[g.scenario].fixture in keep))]
    return Selection(suite=suite, gates=tuple(chosen),
                     partial=(gates is not None),
                     unknown=tuple(unknown),
                     quarantined=tuple(sorted(quarantined)))