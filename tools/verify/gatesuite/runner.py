# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Gate runner: fresh fixture per gate, scenario fixtures for families."""

from __future__ import annotations

import dataclasses
import datetime
import os
import time

from . import artifacts, fixtures, registry
from .model import (BLOCKED, FAIL, FLAKY, PASS, SKIP, Gate, GateContext,
                    GateResult, RunReport, ScenarioContext, ScenarioFailure)
from .report import print_result, print_summary
from .session import FixtureError, FloodError, QemuSession


@dataclasses.dataclass
class RunOptions:
    retries: int = 1
    boot_retries: int = 3
    forensics: bool = False
    keep_on_fail: bool = False
    strict_artifacts: bool = False
    jobs: int = 1
    verbose: bool = False
    gate_cap_s: float = 300.0
    scenario_cap_s: float = 1800.0
    shard: tuple[int, int] | None = None   # (k, n) 1-based; None = whole suite


def _gate_mode(gate: Gate) -> str:
    if gate.timeout_mode:
        return gate.timeout_mode
    if gate.scenario:
        return "scenario"
    if gate.batch:
        return "batch"
    if gate.fixture is None:
        return "static"
    return "fresh"


def timeout_info(gate: Gate, opts: RunOptions, *,
                 mode: str | None = None, timed_out: bool = False) -> dict:
    """Return declared/effective timeout metadata and scope for a gate."""
    m = mode or _gate_mode(gate)
    if m == "scenario":
        cap_s: float | None = opts.scenario_cap_s
        effective_s: float | None = opts.scenario_cap_s
        capped = gate.timeout_s > opts.scenario_cap_s
        enforced_by_runner = True
        start_event, end_event = "after_fixture_prepare", "session_read_until"
        actual_limit = "runner scenario_cap=%.0fs" % opts.scenario_cap_s
    elif m == "static":
        cap_s = None
        effective_s = None
        capped = False
        enforced_by_runner = False
        start_event = "per_phase_internal" if gate.timeout_note else "gate_internal"
        end_event = "no_unified_gate_cap"
        actual_limit = gate.timeout_note or "no unified runner cap"
    else:
        cap_s = opts.gate_cap_s
        effective_s = min(gate.timeout_s, opts.gate_cap_s)
        capped = gate.timeout_s > opts.gate_cap_s
        enforced_by_runner = True
        if m == "multi_session":
            start_event, end_event = "after_session_prepare", "session_read_until"
        else:
            start_event, end_event = "after_fixture_prepare", "session_read_until"
        actual_limit = "runner gate_cap=%.0fs (effective=%.0fs)" % (
            opts.gate_cap_s, effective_s)
    return {
        "declared_s": gate.timeout_s,
        "cap_s": cap_s,
        "effective_s": effective_s,
        "capped": capped,
        "enforced_by_runner": enforced_by_runner,
        "actual_limit": actual_limit,
        "start_event": start_event,
        "end_event": end_event,
        "timed_out": timed_out,
    }


def timeout_audit(gates, opts: RunOptions) -> dict:
    """Summarize declared vs effective timeout caps across selected gates."""
    gate_list = list(gates)
    capped_gates: list[dict] = []
    uncapped_static_gates: list[dict] = []
    standalone_capped = 0
    batched_capped = 0
    max_gate = max(gate_list, key=lambda g: g.timeout_s, default=None)
    for gate in gate_list:
        mode = _gate_mode(gate)
        info = timeout_info(gate, opts, mode=mode)
        if mode == "static":
            uncapped_static_gates.append({
                "gate_id": gate.id,
                "mode": mode,
                "declared_s": info["declared_s"],
                "cap_s": info["cap_s"],
                "effective_s": info["effective_s"],
                "enforced_by_runner": info["enforced_by_runner"],
                "actual_limit": info["actual_limit"],
                "start_event": info["start_event"],
                "end_event": info["end_event"],
            })
        if info["capped"]:
            if mode in ("fresh", "multi_session"):
                standalone_capped += 1
            elif mode == "batch":
                batched_capped += 1
            capped_gates.append({
                "gate_id": gate.id,
                "mode": mode,
                "declared_s": info["declared_s"],
                "cap_s": info["cap_s"],
                "effective_s": info["effective_s"],
                "start_event": info["start_event"],
                "end_event": info["end_event"],
            })
    return {
        "gate_cap_s": opts.gate_cap_s,
        "scenario_cap_s": opts.scenario_cap_s,
        "scope": "post-prepare session waits (QemuSession.read_until)",
        "capped_count": len(capped_gates),
        "standalone_capped_count": standalone_capped,
        "batched_capped_count": batched_capped,
        "max_declared_gate": (max_gate.id, max_gate.timeout_s) if max_gate else None,
        "capped_gates": capped_gates,
        "uncapped_static_gates": uncapped_static_gates,
    }


def _missing_artifacts(gate: Gate, env: artifacts.Env) -> list[str]:
    tags = set(gate.artifacts)
    fix_key = gate.fixture
    if fix_key is None and gate.scenario:
        sc = registry.SCENARIOS.get(gate.scenario)
        fix_key = sc.fixture if sc else None
    tags.update(fixtures.fixture_artifacts(fix_key))
    # Mixed suites start with a 4c environment. Check the BusyBox payload
    # of the actual dual-Linux image, even if the 4c build is absent.
    if fix_key == "8c4g" and env.profile != "8c4g":
        build = os.path.join(env.repo, "build/qemu_virt/8c4g")
        env = dataclasses.replace(env, ramfs=os.path.join(build, "ramfs.cpio"),
                                  rtos_bin=os.path.join(build, "rtos.bin"))
    problems: list[str] = []
    for tag in sorted(tags):
        problems.extend(artifacts.artifact_problems(tag, env))
    return problems


def _session_paths(env: artifacts.Env, tag: str, attempt: int):
    safe = tag.replace(".", "-")
    base = "%s-%d-%d" % (safe, os.getpid(), attempt)
    return (os.path.join(env.run_dir, base + ".sock"),
            os.path.join(env.log_dir, base + ".log"))


def shard_groups(groups, k: int, n: int):
    """Deterministic LPT greedy bin-packing across n shards; returns shard k (1-based)."""
    if n <= 1:
        return list(groups)
    buckets: list[list[tuple[int, int, str, object]]] = [[] for _ in range(n)]
    loads = [0] * n
    for item in sorted(groups, key=lambda g: (-g[1], g[0])):
        idx = min(range(n), key=lambda s: (loads[s], s))
        buckets[idx].append(item)
        loads[idx] += item[1]
    chosen = buckets[k - 1]
    chosen.sort(key=lambda g: g[0])
    return chosen


@dataclasses.dataclass
class _Attempts:
    """A fixture failure never spends or extends the assertion budget."""
    opts: RunOptions
    fixtures: int = 0
    assertions: int = 0
    first_failure: str = ""

    @property
    def number(self) -> int:
        return self.fixtures + self.assertions + 1

    def retry(self, error: Exception, log: str) -> bool:
        if isinstance(error, (FixtureError, FloodError)):
            self.fixtures += 1
            retry = self.fixtures < self.opts.boot_retries
        else:
            self.assertions += 1
            retry = self.assertions < self.opts.retries
        if retry and not self.first_failure:
            self.first_failure = ("attempt 1 log=%s %s: %s"
                                  % (os.path.basename(log),
                                     type(error).__name__, error))[:2000]
            # Preserve the original cause even if a later attempt aborts.
            print("  retry after %s" % self.first_failure, flush=True)
        return retry

    def detail(self, last: BaseException | None = None) -> str:
        if last is None:
            return self.first_failure
        if not self.first_failure:
            return str(last)[:2000]
        return "%s\n%s" % (str(last)[:999], self.first_failure[:1000])


def _prepare(session, fixture, env, name):
    # The outer loop owns the boot budget. Nested retries multiply it.
    try:
        session.start(env.banner, retries=1)
        fixture.prepare(session, env)
    except (FixtureError, FloodError):
        raise
    except Exception as e:
        raise FixtureError("fixture %s: %s" % (name, str(e)[:1500])) from e


def _open_fixture_session(fixture, env: artifacts.Env, tag: str,
                          attempt: int, name: str) -> tuple[QemuSession, str]:
    sock, log = _session_paths(env, tag, attempt)
    return QemuSession(fixture.qemu_args(env, sock), sock, log, name=name), log


def _run_fresh(gate: Gate, env: artifacts.Env,
               opts: RunOptions) -> GateResult:
    fixture = fixtures.get(gate.fixture)
    if fixture is None:
        raise RuntimeError("gate %s has unknown fixture %r"
                           % (gate.id, gate.fixture))
    last: Exception | None = None
    log = ""
    duration = 0.0
    budget = _Attempts(opts)
    while True:
        attempt = budget.number
        session, log = _open_fixture_session(
            fixture, env, "g-%s" % gate.id, attempt, "gate-%s" % gate.id)
        t0 = time.monotonic()
        try:
            _prepare(session, fixture, env, gate.fixture)
            session.gate_deadline = time.monotonic() + min(gate.timeout_s,
                                                      opts.gate_cap_s)
            ctx = GateContext(session, gate, gate.fixture, env)
            gate.fn(ctx)
            duration = time.monotonic() - t0
            status = PASS if attempt == 1 else FLAKY
            session.close()
            return GateResult(gate.id, gate.name, gate.fixture, status,
                              duration, detail=budget.first_failure,
                              log_path=log, attempts=attempt,
                              timeout=timeout_info(gate, opts, mode="fresh",
                                                   timed_out=False))
        except (FloodError, FixtureError) as e:
            last = e
            duration = time.monotonic() - t0
            if opts.forensics:
                print("  gate %s attempt %d fixture: %s"
                      % (gate.id, attempt, e))
            session.close()
            if not budget.retry(e, log):
                break
        except Exception as e:
            last = e
            duration = time.monotonic() - t0
            tail = session.tail(4000).decode(errors="replace")
            if opts.forensics:
                print("  gate %s attempt %d failed: %s\n--- output tail ---\n%s"
                      % (gate.id, attempt, e, tail))
            if budget.retry(e, log):
                session.close()
                continue
            session.close(keep=opts.keep_on_fail)
            return GateResult(gate.id, gate.name, gate.fixture, FAIL,
                              duration, detail=budget.detail(e), log_path=log,
                              attempts=attempt,
                              timeout=timeout_info(
                                  gate, opts, mode="fresh",
                                  timed_out=isinstance(e, TimeoutError)))
    return GateResult(gate.id, gate.name, gate.fixture, BLOCKED,
                      duration, detail=budget.detail(last), log_path=log,
                      attempts=attempt,
                      timeout=timeout_info(
                          gate, opts, mode="fresh",
                          timed_out=isinstance(last, TimeoutError)))


def _run_scenario(key: str, gates: list[Gate], env: artifacts.Env,
                  opts: RunOptions) -> list[GateResult]:
    sc = registry.SCENARIOS[key]
    fixture = fixtures.get(sc.fixture)
    if fixture is None:
        return [GateResult(g.id, g.name, sc.fixture, BLOCKED,
                           detail="unknown fixture %r" % sc.fixture)
                for g in gates]
    selected = {g.id for g in gates}
    rep = gates[0]
    last: Exception | None = None
    budget = _Attempts(opts)
    while True:
        attempt = budget.number
        session, log = _open_fixture_session(
            fixture, env, "sc-%s-a%d" % (key, attempt), 1, "scenario-" + key)
        results: list[GateResult] = []
        keep = False
        t0 = time.monotonic()
        try:
            _prepare(session, fixture, env, sc.fixture)
            session.gate_deadline = time.monotonic() + opts.scenario_cap_s
            ctx = ScenarioContext(session, rep, sc.fixture, selected, results)
            sc.fn(ctx)
            return results
        except (FloodError, FixtureError) as e:
            last = e
            if opts.forensics:
                print("  scenario %s attempt %d fixture: %s"
                      % (key, attempt, e))
            if not budget.retry(e, log):
                break
        except ScenarioFailure as f:
            last = f
            if budget.retry(f, log):
                if opts.forensics:
                    print("  scenario %s attempt %d gate %s failed: %s"
                          % (key, attempt, f.gate_id, f.cause))
                continue
            results.append(GateResult(
                f.gate_id, f.name, sc.fixture, FAIL,
                time.monotonic() - t0, detail=budget.detail(f.cause),
                log_path=log, scenario=key, attempts=attempt,
                timeout=timeout_info(
                    rep, opts, mode="scenario",
                    timed_out=isinstance(f.cause, TimeoutError))))
            done = {r.gate_id for r in results}
            for g in gates:
                if g.id not in done:
                    results.append(GateResult(
                        g.id, g.name, sc.fixture, SKIP, 0.0,
                        detail="blocked_by=%s" % f.gate_id, log_path=log,
                        scenario=key,
                        timeout=timeout_info(g, opts, mode="scenario")))
            keep = opts.keep_on_fail
            return results
        except Exception as e:
            if opts.forensics:
                print("  scenario %s failed: %s\n--- output tail ---\n%s"
                      % (key, e, session.tail(4000).decode(errors="replace")))
            done = {r.gate_id for r in results}
            if selected <= done:
                # An exception after the final check still invalidates the run.
                results[-1].status = FAIL
                results[-1].detail = budget.detail(e)
                results[-1].timeout = timeout_info(
                    rep, opts, mode="scenario",
                    timed_out=isinstance(e, TimeoutError))
            for g in gates:
                if g.id not in done:
                    results.append(GateResult(
                        g.id, g.name, sc.fixture, BLOCKED,
                        time.monotonic() - t0,
                        detail="fixture: %s" % budget.detail(e),
                        log_path=log, scenario=key, attempts=attempt,
                        timeout=timeout_info(
                            g, opts, mode="scenario",
                            timed_out=isinstance(e, TimeoutError))))
            return results
        finally:
            # Emit only the final attempt, after its retry status is known.
            for r in results:
                r.attempts = attempt
                r.log_path = log
                if not r.timeout:
                    r.timeout = timeout_info(rep, opts, mode="scenario")
                if attempt > 1 and r.status == PASS:
                    r.status = FLAKY
                    r.detail = budget.first_failure
            session.close(keep=keep)
    return [GateResult(g.id, g.name, sc.fixture, BLOCKED,
                       detail="fixture: %s" % budget.detail(last),
                       scenario=key, attempts=attempt, log_path=log,
                       timeout=timeout_info(
                           g, opts, mode="scenario",
                           timed_out=isinstance(last, TimeoutError)))
            for g in gates]


def _run_batch(key: str, gates: list[Gate], env: artifacts.Env,
               opts: RunOptions) -> list[GateResult]:
    """Share one boot while evaluating each gate independently.

    A gate that fails is retried on a fresh boot (same --retries
    semantics); a fixture that cannot be established is retried up to
    --boot-retries and then reported BLOCKED for that gate.  The batch
    keeps the remaining gates on the (re)booted session.
    """
    fixture = fixtures.get(gates[0].fixture)
    if fixture is None:
        return [GateResult(g.id, g.name, gates[0].fixture or "?", BLOCKED,
                           detail="unknown fixture %r" % gates[0].fixture)
                for g in gates]
    out: list[GateResult] = []
    session: QemuSession | None = None
    log = ""  # Shared gates use the log of the session that booted them.
    for gate in gates:
        last: Exception | None = None
        duration = 0.0
        status = FAIL
        budget = _Attempts(opts)
        while True:
            attempt = budget.number
            if session is None:
                session, log = _open_fixture_session(
                    fixture, env, "b-%s-g-%s" % (key, gate.id),
                    attempt, "batch-" + key)
                try:
                    _prepare(session, fixture, env, gate.fixture)
                except (FixtureError, FloodError) as e:
                    last = e
                    session.close()
                    session = None
                    if opts.forensics:
                        print("  batch %s gate %s attempt %d fixture: %s"
                              % (key, gate.id, attempt, e))
                    if not budget.retry(e, log):
                        break
                    continue
            t0 = time.monotonic()
            session.gate_deadline = time.monotonic() + min(gate.timeout_s,
                                                      opts.gate_cap_s)
            ctx = GateContext(session, gate, gate.fixture, env)
            try:
                gate.fn(ctx)
                duration = time.monotonic() - t0
                status = PASS if attempt == 1 else FLAKY
                last = None
                break
            except Exception as e:
                duration = time.monotonic() - t0
                last = e
                if opts.forensics:
                    print("  batch %s gate %s attempt %d failed: %s"
                          % (key, gate.id, attempt, e))
                if not budget.retry(e, log):
                    session.close(keep=opts.keep_on_fail and
                                  not isinstance(e, (FixtureError, FloodError)))
                    session = None
                    break
                session.close()
                session = None
        if last is not None:
            status = (BLOCKED if isinstance(last, (FixtureError, FloodError))
                      else FAIL)
        out.append(GateResult(gate.id, gate.name, gate.fixture or "?", status,
                              duration,
                              detail=budget.detail(last),
                              log_path=log,
                              attempts=attempt,
                              timeout=timeout_info(
                                  gate, opts, mode="batch",
                                  timed_out=isinstance(last, TimeoutError))))
    if session is not None:
        session.close()
    return out


def _run_static(gate: Gate, env: artifacts.Env,
                opts: RunOptions) -> GateResult:
    last: Exception | None = None
    last_log = ""
    last_sessions: list[dict] = []
    last_mode = "static"
    duration = 0.0
    budget = _Attempts(opts)
    while True:
        attempt = budget.number
        effective_s = min(gate.timeout_s, opts.gate_cap_s)
        is_last_assertion = (budget.assertions + 1) >= opts.retries
        ctx = GateContext(
            None, gate, "static", env,
            timeout_budget_s=effective_s,
            session_factory=QemuSession,
            attempt=attempt,
            keep_on_fail=(opts.keep_on_fail and is_last_assertion),
            forensics=opts.forensics,
        )
        t0 = time.monotonic()
        try:
            gate.fn(ctx)
            duration = time.monotonic() - t0
            mode = "multi_session" if ctx.sessions else "static"
            status = PASS if attempt == 1 else FLAKY
            return GateResult(
                gate.id, gate.name, "static", status, duration,
                detail=budget.first_failure,
                log_path=ctx.last_log_path(),
                attempts=attempt,
                timeout=timeout_info(gate, opts, mode=mode, timed_out=False),
                sessions=list(ctx.sessions),
            )
        except (FloodError, FixtureError) as e:
            duration = time.monotonic() - t0
            last = e
            last_log = ctx.last_log_path()
            last_sessions = list(ctx.sessions)
            last_mode = "multi_session" if ctx.sessions else "static"
            if opts.forensics:
                print("  gate %s attempt %d fixture: %s"
                      % (gate.id, attempt, e))
            if not budget.retry(e, last_log):
                break
        except Exception as e:
            duration = time.monotonic() - t0
            last = e
            last_log = ctx.last_log_path()
            last_sessions = list(ctx.sessions)
            last_mode = "multi_session" if ctx.sessions else "static"
            if budget.retry(e, last_log):
                continue
            detail = budget.detail(e)
            if (ctx.failed_session is not None
                    and ctx.failed_session["phase"] not in detail):
                detail = ("phase=%s %s"
                          % (ctx.failed_session["phase"], detail))[:2000]
            return GateResult(
                gate.id, gate.name, "static", FAIL, duration,
                detail=detail,
                log_path=last_log,
                attempts=attempt,
                timeout=timeout_info(
                    gate, opts, mode=last_mode,
                    timed_out=isinstance(e, TimeoutError)),
                sessions=last_sessions,
            )
    return GateResult(
        gate.id, gate.name, "static", BLOCKED, duration,
        detail=budget.detail(last),
        log_path=last_log,
        attempts=attempt,
        timeout=timeout_info(
            gate, opts, mode=last_mode,
            timed_out=isinstance(last, TimeoutError)),
        sessions=last_sessions,
    )


def build_groups(gates, order_map: dict[str, int] | None = None):
    """Group scenario gates and shared-boot batches with calibrated shard weights."""
    if order_map is None:
        order_map = {g.id: idx for idx, g in enumerate(gates)}
    groups: list[tuple[int, int, str, object]] = []
    scen: dict[str, list[Gate]] = {}
    bat: dict[str, list[Gate]] = {}
    for gate in gates:
        if gate.scenario:
            scen.setdefault(gate.scenario, []).append(gate)
        elif gate.batch:
            bat.setdefault(gate.batch, []).append(gate)
        else:
            w = fixtures.fixture_weight(gate.fixture) + gate.weight
            groups.append((order_map[gate.id], w, "gate", gate))
    for key, gs in scen.items():
        sc = registry.SCENARIOS[key]
        w = fixtures.fixture_weight(sc.fixture) + sum(1 + g.weight for g in gs)
        groups.append((min(order_map[g.id] for g in gs), w,
                       "scenario", (key, gs)))
    for key, gs in bat.items():
        w = (fixtures.fixture_weight(gs[0].fixture)
             + sum(1 + g.weight for g in gs))
        groups.append((min(order_map[g.id] for g in gs), w,
                       "batch", (key, gs)))
    groups.sort(key=lambda x: x[0])
    return groups


def group_gates(groups):
    for _, _, kind, payload in groups:
        if kind == "gate":
            yield payload
        else:
            yield from payload[1]


def run(selection, env: artifacts.Env | None = None,
        opts: RunOptions | None = None) -> RunReport:
    env = env or artifacts.load_env()
    opts = opts or RunOptions()
    started = datetime.datetime.now(datetime.timezone.utc)
    t0 = time.monotonic()
    report = RunReport(suite=selection.suite, partial=selection.partial,
                       started_utc=started.strftime("%Y-%m-%dT%H:%M:%SZ"),
                       env={"version": env.version, "work": env.work,
                            "qemu": env.qemu})

    # Assign ownership before checking machine-specific dependencies.
    order_map = {g.id: idx for idx, g in enumerate(selection.gates)}
    groups = build_groups(selection.gates, order_map)
    if opts.shard:
        k, n = opts.shard
        groups = shard_groups(groups, k, n)
        print("shard %d/%d: %d of the selected groups run here (weight=%d)"
              % (k, n, len(groups), sum(g[1] for g in groups)))

    owned = sorted(group_gates(groups), key=lambda g: order_map[g.id])
    report.expected_ids = tuple(g.id for g in (owned if opts.shard else selection.gates))
    report.timeouts = timeout_audit(
        owned if opts.shard else selection.gates, opts)
    runnable = []
    for gate in owned:
        problems = _missing_artifacts(gate, env)
        if problems:
            status = BLOCKED if opts.strict_artifacts else SKIP
            result = GateResult(gate.id, gate.name, gate.fixture or "static",
                                status, detail="; ".join(problems),
                                timeout=timeout_info(gate, opts))
            report.results.append(result)
            print_result(result)
        else:
            runnable.append(gate)

    for _, _, kind, payload in build_groups(runnable, order_map):
        if kind == "scenario":
            key, gates = payload
            rs = _run_scenario(key, gates, env, opts)
            report.results.extend(rs)
            for r in rs:
                print_result(r)
        elif kind == "batch":
            key, gates = payload
            for r in _run_batch(key, gates, env, opts):
                report.results.append(r)
                print_result(r)
        else:
            gate = payload
            if gate.fixture is None:
                r = _run_static(gate, env, opts)
            else:
                r = _run_fresh(gate, env, opts)
            report.results.append(r)
            print_result(r)

    report.results.sort(key=lambda r: order_map.get(r.gate_id, 999999))
    report.duration_s = time.monotonic() - t0
    print_summary(report)
    return report
