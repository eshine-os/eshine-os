# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Gate and scenario registry.

Gates are identified by stable `<NN>.<subsystem>.<name>` strings (e.g.
`02.host.mmu`, `06.rtos.boot`, `33.user.signals`, `54.net.vm0_vm2_udp`)
and registered in sequential subsystem order.
"""

from __future__ import annotations

import dataclasses
import re
import sys
from typing import Callable

from .model import Gate, GateContext, ScenarioContext

ID_RE = re.compile(r"^\d{2,}\.[a-z][a-z0-9_]*\.[a-z][a-z0-9_]*$")

GATE: dict[str, Gate] = {}
RETIRED: dict[str, str] = {}
SCENARIO_IDS: dict[str, tuple[str, ...]] = {}
ORDER: list[str] = []


@dataclasses.dataclass
class ScenarioDef:
    key: str
    fixture: str
    gate_ids: tuple[str, ...]
    fn: Callable[[ScenarioContext], None]


SCENARIOS: dict[str, ScenarioDef] = {}


@dataclasses.dataclass(frozen=True)
class Step:
    """A declarative command/expect step."""

    send: str | None
    expect: str
    fail_if: str | None = None
    timeout_s: float = 60.0
    guest: bool = False


def _steps_fn(steps: tuple[Step, ...]):
    def run(ctx: GateContext) -> None:
        s = ctx.s
        epoch = 0
        for st in steps:
            pos = ctx.mark()
            if st.send is not None:
                epoch = pos
                line = st.send if st.send.endswith("\n") else st.send + "\n"
                if st.guest:
                    s.send_guest(line)
                else:
                    s.send(line)
            search = pos if st.send is not None else epoch
            s.expect(st.expect, st.timeout_s, start=search)
            if st.fail_if is not None:
                chunk = s.buf[search:]
                if st.fail_if.encode() in chunk:
                    raise AssertionError(
                        "forbidden needle %r in output" % st.fail_if)
    return run


def gate(gate_id: str, name: str, *,
         fixture: str | None = "host",
         suites: tuple[str, ...] = ("green",),
         artifacts: tuple[str, ...] = ("elf",),
         timeout_s: float = 120.0,
         timing: bool = False,
         scenario: str | None = None,
         batch: str | None = None,
         isolated: bool = False,
         weight: int = 0,
         status: str = "active",
         reason: str = "",
         timeout_mode: str | None = None,
         timeout_note: str = "",
         steps: tuple[Step, ...] | None = None,
         fn: Callable[[GateContext], None] | None = None):
    """Register a gate.  Use as a decorator or with steps=/fn=."""
    def register(callable_fn):
        if gate_id in GATE:
            raise ValueError("duplicate gate id %r" % gate_id)
        if gate_id in RETIRED:
            raise ValueError("gate %r is retired" % gate_id)
        if status == "retired":
            RETIRED[gate_id] = reason
            return callable_fn
        GATE[gate_id] = Gate(
            id=gate_id, name=name, fixture=fixture,
            fn=callable_fn, suites=frozenset(suites),
            artifacts=frozenset(artifacts), timeout_s=timeout_s,
            timing=timing, scenario=scenario, batch=batch,
            isolated=isolated, weight=weight,
            status=status, reason=reason,
            timeout_mode=timeout_mode, timeout_note=timeout_note)
        ORDER.append(gate_id)
        return callable_fn

    if steps is not None or fn is not None:
        register(fn if fn is not None else _steps_fn(steps))
        return None
    return register


def scenario(key: str, fixture: str, gate_ids: tuple[str, ...]):
    """Register a stateful scenario fixture."""
    def deco(callable_fn):
        if key in SCENARIOS:
            raise ValueError("duplicate scenario %r" % key)
        SCENARIOS[key] = ScenarioDef(key, fixture, gate_ids, callable_fn)
        return callable_fn
    return deco


def scenario_gate(gate_id: str, name: str, key: str, *,
                  suites: tuple[str, ...] = ("green",),
                  timing: bool = False):
    """Register a gate that is executed by scenario `key`."""
    return gate(gate_id, name, fixture=None, suites=suites,
                timing=timing, scenario=key,
                fn=lambda ctx: None)


def validate() -> list[str]:
    errors: list[str] = []
    seen_suffix: dict[str, str] = {}
    for idx, gid in enumerate(ORDER, 1):
        g = GATE[gid]
        if not ID_RE.match(gid):
            errors.append("gate %r must match <NN>.<subsystem>.<name>" % gid)
        else:
            num_s, suffix = gid.split(".", 1)
            num = int(num_s)
            if num != idx:
                errors.append("gate %r has number %d, expected %02d"
                              % (gid, num, idx))
            if suffix in seen_suffix:
                errors.append("duplicate gate suffix %r (%s and %s)"
                              % (suffix, seen_suffix[suffix], gid))
            else:
                seen_suffix[suffix] = gid
        if g.scenario is None:
            continue
        sc = SCENARIOS.get(g.scenario)
        if sc is None:
            errors.append("gate %r references unknown scenario %r"
                          % (gid, g.scenario))
        elif gid not in sc.gate_ids:
            errors.append("gate %r missing from scenario %r ids"
                          % (gid, g.scenario))
    for key, sc in SCENARIOS.items():
        for gid in sc.gate_ids:
            g = GATE.get(gid)
            if g is None:
                if gid not in RETIRED:
                    errors.append("scenario %r references unknown gate %r"
                                  % (key, gid))
            elif g.scenario != key:
                errors.append("gate %r claims scenario %r, scenario says %r"
                              % (gid, g.scenario, key))
    return errors


def load_all() -> None:
    """Import all gate modules so decorators register themselves."""
    from . import gates  # noqa: F401  (import for side effects)


BATCH_SIZE = 8
BATCHES: dict[str, tuple[str, ...]] = {}


def _assign_batches(gates: dict[str, Gate]) -> None:
    BATCHES.clear()
    explicit: dict[str, list[str]] = {}
    for gid, g in gates.items():
        if g.batch:
            explicit.setdefault(g.batch, []).append(gid)
    for key, gids in explicit.items():
        BATCHES[key] = tuple(gids)

    for fix in ("host", "vm0"):
        cand = [gid for gid, g in gates.items()
                if g.status == "active" and g.fixture == fix
                and g.scenario is None and g.batch is None
                and not g.isolated]
        for i in range(0, len(cand), BATCH_SIZE):
            chunk = tuple(cand[i:i + BATCH_SIZE])
            key = "%s-%02d" % (fix, i // BATCH_SIZE + 1)
            BATCHES[key] = chunk
            for gid in chunk:
                gates[gid] = dataclasses.replace(gates[gid], batch=key)


def collect() -> dict[str, Gate]:
    load_all()
    errors = validate()
    if errors:
        for e in errors:
            print("registry: " + e, file=sys.stderr)
        raise SystemExit("gate registry invalid")
    out = {gid: GATE[gid] for gid in ORDER}
    _assign_batches(out)
    return out


def name_of(gate_id: str) -> str:
    g = GATE.get(gate_id)
    if g is not None:
        return g.name
    return RETIRED.get(gate_id, "retired")