# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Run concurrent workloads against one persistent VM fixture."""
import argparse
from collections import deque
from concurrent.futures import ThreadPoolExecutor
import json
import subprocess
import time

WORK = ("fork-exec", "acl-grant-revoke-regrant", "udp-vm0-vm2")


def main():
    parser = argparse.ArgumentParser()
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("adapter", nargs="?")
    source.add_argument("--qemu", action="store_true", help="use the built-in 4c fixture")
    parser.add_argument("--seconds", type=int, default=28800)
    parser.add_argument("--interval", type=int, default=60)
    args = parser.parse_args()
    if min(args.seconds, args.interval) < 1:
        parser.error("duration and sample interval must be positive")

    def invoke(action):
        return subprocess.check_output([args.adapter, action], timeout=120, text=True)

    if args.qemu:
        from three_domain import world
        from soak_qemu import Soak
        with world("4c") as (s, env):
            fixture = Soak(s, env)
            run(args, fixture.pools, fixture.round)
    else:
        with ThreadPoolExecutor(max_workers=len(WORK)) as workers:
            run(args, lambda: json.loads(invoke("pools")), lambda: list(workers.map(invoke, WORK)))


def run(args, snapshot, workload):
    history = deque(maxlen=5)
    start = time.monotonic()
    rounds = samples = 0
    first, peaks = {}, {}

    def sample():
        nonlocal samples
        data = snapshot()
        pools = data["used"]
        print(json.dumps(dict(rounds=rounds, elapsed=time.monotonic() - start,
                              sample=data)), flush=True)
        if (not data["boot"] or not isinstance(pools, dict) or not pools or
                any(type(n) is not int or n < 0 for n in pools.values())):
            raise ValueError("invalid pool snapshot")
        if history and (history[0]["boot"] != data["boot"] or
                        history[0]["used"].keys() != pools.keys()):
            raise RuntimeError("boot or pool set changed")
        samples += 1
        for name, value in pools.items():
            first.setdefault(name, value)
            peaks[name] = max(value, peaks.get(name, 0))
        history.append(data)
        if len(history) == history.maxlen:
            for name in pools:
                counts = [s["used"][name] for s in history]
                if all(a <= b for a, b in zip(counts, counts[1:])) and counts[-1] > counts[0]:
                    raise RuntimeError(f"monotonic pool growth: {name} {counts}")

    result = "FAIL"
    try:
        sample()
        last = start
        while time.monotonic() - start < args.seconds:
            workload()
            rounds += 1
            if time.monotonic() - last >= args.interval or time.monotonic() - start >= args.seconds:
                sample()
                last = time.monotonic()
        if not rounds:
            raise RuntimeError("no workload completed")
        if len(history) < history.maxlen:
            raise RuntimeError("insufficient pool samples")
        result = "PASS"
    finally:
        last_used = history[-1]["used"] if history else {}
        print(json.dumps(dict(result=result, rounds=rounds, samples=samples,
                              elapsed_seconds=time.monotonic() - start,
                              first=first, last=last_used, peaks=peaks,
                              delta={k: v - first[k] for k, v in last_used.items()})), flush=True)


if __name__ == "__main__":
    main()
