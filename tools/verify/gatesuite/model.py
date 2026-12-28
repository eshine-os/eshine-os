# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Data model for the fixture-based gate suite."""

from __future__ import annotations

from collections import Counter
from contextlib import contextmanager
import dataclasses
import os
import time
from typing import Callable, Iterable

from .session import FixtureError, FloodError, QemuSession

PASS = "PASS"
FAIL = "FAIL"
SKIP = "SKIP"
BLOCKED = "BLOCKED"
FLAKY = "FLAKY"

SUITES = ("8c4g", "smoke", "green", "heavy", "all")
TIMING_SUITE = "timing"


@dataclasses.dataclass(frozen=True)
class Gate:
    """One gate definition; the callable receives a GateContext."""

    id: str
    name: str
    fixture: str | None
    fn: Callable[["GateContext"], None]
    suites: frozenset[str] = frozenset({"green"})
    artifacts: frozenset[str] = frozenset({"elf"})
    timeout_s: float = 120.0
    timing: bool = False
    scenario: str | None = None
    batch: str | None = None      # shared-boot batch key (runner reuses one QEMU)
    isolated: bool = False        # True = run in its own fresh QEMU boot
    weight: int = 0               # extra shard-balancing cost weight
    status: str = "active"        # active | retired | quarantined
    reason: str = ""
    timeout_mode: str | None = None
    timeout_note: str = ""

    def selected_by(self, suite: str) -> bool:
        if self.status == "retired":
            return False
        if suite == "all":
            return True
        if suite == TIMING_SUITE:
            return self.timing
        return suite in self.suites


@dataclasses.dataclass
class GateResult:
    gate_id: str
    name: str
    fixture: str
    status: str
    duration_s: float = 0.0
    detail: str = ""
    log_path: str = ""
    scenario: str | None = None
    attempts: int = 1
    streamed: bool = False
    timeout: dict = dataclasses.field(default_factory=dict)
    sessions: list[dict] = dataclasses.field(default_factory=list)

    def as_dict(self) -> dict:
        return dataclasses.asdict(self)


def coverage_error(expected: Iterable[str], actual: Iterable[str]) -> str:
    wanted = set(expected)
    counts = Counter(actual)
    if not wanted:
        return "empty gate selection"
    if counts == Counter(wanted):
        return ""
    return "missing=%s unexpected=%s duplicate=%s" % (
        sorted(wanted - counts.keys()), sorted(counts.keys() - wanted),
        sorted(gid for gid, count in counts.items() if count > 1))


@dataclasses.dataclass
class RunReport:
    results: list[GateResult] = dataclasses.field(default_factory=list)
    suite: str = "all"
    started_utc: str = ""
    duration_s: float = 0.0
    env: dict = dataclasses.field(default_factory=dict)
    partial: bool = False
    expected_ids: tuple[str, ...] = ()
    timeouts: dict = dataclasses.field(default_factory=dict)

    def counts(self) -> dict[str, int]:
        out = {PASS: 0, FAIL: 0, SKIP: 0, BLOCKED: 0, FLAKY: 0}
        for r in self.results:
            out[r.status] = out.get(r.status, 0) + 1
        return out

    def red(self) -> list[GateResult]:
        return [r for r in self.results if r.status != PASS or r.attempts != 1]

    def coverage_error(self) -> str:
        return coverage_error(self.expected_ids, (r.gate_id for r in self.results))

    def exit_code(self) -> int:
        return int(bool(self.red() or self.coverage_error()))

    def summary_line(self) -> str:
        c = self.counts()
        red = "[" + ",".join(r.gate_id for r in self.red()) + "]"
        kind = "PARTIAL-PASS" if self.partial else "PASS"
        if self.exit_code():
            kind = "FAIL"
        return ("RESULT %s gates=%d pass=%d fail=%d skip=%d blocked=%d "
                "flaky=%d red=%s duration=%.1fs"
                % (kind, len(self.results), c.get(PASS, 0),
                   c.get(FAIL, 0), c.get(SKIP, 0), c.get(BLOCKED, 0),
                   c.get(FLAKY, 0), red, self.duration_s))


class ScenarioFailure(Exception):
    """A selected scenario gate's assertion failed; later steps are SKIP."""

    def __init__(self, gate_id: str, name: str, cause: BaseException):
        super().__init__("%s: %s" % (gate_id, cause))
        self.gate_id = gate_id
        self.name = name
        self.cause = cause


class GateContext:
    """Per-gate execution context passed to a gate function."""

    def __init__(self, session, gate: Gate, fixture_name: str, env=None, *,
                 timeout_budget_s: float | None = None,
                 session_factory=None,
                 attempt: int = 1,
                 keep_on_fail: bool = False,
                 forensics: bool = False):
        self.s = session
        self.gate = gate
        self.fixture_name = fixture_name
        self.env = env
        self.state: dict = {}
        self.timeout_budget_s = timeout_budget_s
        self._remaining_budget_s = timeout_budget_s
        self._session_factory = session_factory
        self.attempt = attempt
        self.keep_on_fail = keep_on_fail
        self.forensics = forensics
        self.sessions: list[dict] = []
        self.failed_session: dict | None = None

    def mark(self) -> int:
        return len(self.s.buf)

    def fail(self, message: str):
        raise AssertionError(message)

    def last_log_path(self) -> str:
        if self.failed_session is not None:
            return self.failed_session["log_path"]
        if self.sessions:
            return self.sessions[-1]["log_path"]
        return ""

    @contextmanager
    def child_session(self, phase: str, args_fn, *, prepare=None):
        """Manage a correlated child QEMU session under the shared gate budget."""
        if self.env is None:
            raise RuntimeError("gate %s child_session requires env" % self.gate.id)
        factory = self._session_factory or QemuSession
        idx = len(self.sessions) + 1
        safe_gate = self.gate.id.replace(".", "-")
        safe_phase = phase.replace(".", "-")
        tag = "g-%s-a%d-s%d-%s" % (safe_gate, self.attempt, idx, safe_phase)
        base = "%s-%d" % (tag, os.getpid())
        sock = os.path.join(self.env.run_dir, base + ".sock")
        log = os.path.join(self.env.log_dir, base + ".log")
        args = args_fn(sock) if callable(args_fn) else list(args_fn)
        rec = {
            "index": idx,
            "phase": phase,
            "name": tag,
            "log_path": log,
            "duration_s": 0.0,
            "status": "RUNNING",
            "error": "",
        }
        self.sessions.append(rec)
        s = factory(args, sock, log, name=tag)
        t_start = time.monotonic()
        t_work: float | None = None
        keep = False
        try:
            if prepare is not None:
                try:
                    prepare(s)
                except (FixtureError, FloodError) as e:
                    rec["status"] = "FIXTURE_ERROR"
                    rec["error"] = ("%s: %s" % (type(e).__name__, e))[:500]
                    self.failed_session = rec
                    raise
                except Exception as e:
                    err = FixtureError("session %s: %s" % (phase, str(e)[:1500]))
                    rec["status"] = "FIXTURE_ERROR"
                    rec["error"] = ("%s: %s" % (type(err).__name__, err))[:500]
                    self.failed_session = rec
                    raise err from e
            if self._remaining_budget_s is not None:
                if self._remaining_budget_s <= 0:
                    raise TimeoutError(
                        "gate deadline exceeded before session %r" % phase)
                s.gate_deadline = time.monotonic() + self._remaining_budget_s
            t_work = time.monotonic()
            yield s
            rec["status"] = "OK"
        except (FixtureError, FloodError) as e:
            if rec["status"] == "RUNNING":
                rec["status"] = "FIXTURE_ERROR"
                rec["error"] = ("%s: %s" % (type(e).__name__, e))[:500]
                self.failed_session = rec
            raise
        except Exception as exc:
            rec["status"] = "TIMEOUT" if isinstance(exc, TimeoutError) else "FAIL"
            rec["error"] = ("%s: %s" % (type(exc).__name__, exc))[:500]
            self.failed_session = rec
            keep = bool(self.keep_on_fail)
            if self.forensics:
                tail = s.tail(4000).decode(errors="replace")
                print("  gate %s session %s (%s) failed: %s\n--- output tail ---\n%s"
                      % (self.gate.id, idx, phase, exc, tail))
            raise
        finally:
            now = time.monotonic()
            rec["duration_s"] = round(now - t_start, 3)
            if t_work is not None and self._remaining_budget_s is not None:
                self._remaining_budget_s = max(
                    0.0, self._remaining_budget_s - (now - t_work))
            s.close(keep=keep)


class ScenarioContext(GateContext):
    """Scenario context: actions always run, checks emit selected results."""

    def __init__(self, session, gate: Gate, fixture_name: str,
                 selected: set[str], results_out: list[GateResult]):
        super().__init__(session, gate, fixture_name)
        self.selected = selected
        self.results = results_out
        self._t0 = time.monotonic()

    def check(self, gate_id: str, name: str, fn: Callable[[], None]):
        """Run an assertion for gate_id when selected; record PASS."""
        if gate_id not in self.selected:
            return
        t0 = time.monotonic()
        try:
            fn()
        except (FixtureError, FloodError):
            raise
        except Exception as e:
            raise ScenarioFailure(gate_id, name, e) from e
        result = GateResult(
            gate_id=gate_id, name=name, fixture=self.fixture_name,
            status=PASS, duration_s=time.monotonic() - t0,
            scenario=self.gate.scenario)
        self.results.append(result)

    def emit(self, gate_id: str, name: str):
        if gate_id in self.selected:
            result = GateResult(
                gate_id=gate_id, name=name, fixture=self.fixture_name,
                status=PASS, duration_s=0.0, scenario=self.gate.scenario)
            self.results.append(result)


def mark_selected(gates: Iterable[Gate], selected: set[str]) -> None:
    """Default selection helper used by gate modules' scenario functions."""
    selected.update(g.id for g in gates)