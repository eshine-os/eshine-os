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
    parser.add_argument("adapter")
    parser.add_argument("--seconds", type=int, default=28800)
    parser.add_argument("--interval", type=int, default=60)
    args = parser.parse_args()
    if min(args.seconds, args.interval) < 1:
        parser.error("duration and sample interval must be positive")

    def invoke(action):
        return subprocess.check_output([args.adapter, action], timeout=120, text=True)

    history = deque(maxlen=5)
    start = time.monotonic()
    rounds = 0

    def sample():
        data = json.loads(invoke("pools"))
        pools = data["used"]
        print(json.dumps(dict(rounds=rounds, elapsed=time.monotonic() - start,
                              sample=data)), flush=True)
        if (not data["boot"] or not isinstance(pools, dict) or not pools or
                any(type(n) is not int or n < 0 for n in pools.values())):
            raise ValueError("invalid pool snapshot")
        if history and (history[0]["boot"] != data["boot"] or
                        history[0]["used"].keys() != pools.keys()):
            raise RuntimeError("boot or pool set changed")
        history.append(data)
        if len(history) == history.maxlen:
            for name in pools:
                counts = [s["used"][name] for s in history]
                if all(a <= b for a, b in zip(counts, counts[1:])) and counts[-1] > counts[0]:
                    raise RuntimeError(f"monotonic pool growth: {name} {counts}")

    sample()
    last = start
    with ThreadPoolExecutor(max_workers=len(WORK)) as workers:
        while time.monotonic() - start < args.seconds:
            list(workers.map(invoke, WORK))
            rounds += 1
            if time.monotonic() - last >= args.interval or time.monotonic() - start >= args.seconds:
                sample()
                last = time.monotonic()
    if not rounds:
        raise RuntimeError("no workload completed")
    if len(history) < history.maxlen:
        raise RuntimeError("insufficient pool samples")


if __name__ == "__main__":
    main()
