# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Collect latency samples or run a read-only VM2 throughput benchmark."""
import argparse
from collections import Counter
from datetime import datetime, timezone
import json
import math
import subprocess


def _collect_fio(run, target):
    data = json.loads(run("fio", "--readonly", "--name=read", "--rw=read",
                          "--filename=" + target, "--size=64m", "--output-format=json"))
    job = data["jobs"][0]
    if job["error"]:
        raise ValueError("fio job failed")
    return {"bytes_per_second": job["read"]["bw_bytes"]}


def _collect_iperf3(run, target):
    data = json.loads(run("iperf3", "-c", target, "-J"))
    return {"bits_per_second": data["end"]["sum_received"]["bits_per_second"]}


def _collect_samples(run, name, target):
    samples = [int(s) for s in run(target, name).splitlines()]
    if not samples or min(samples) < 0:
        raise ValueError("expected nonnegative integer microsecond samples")
    bins = Counter(x // 1000 for x in samples)
    return dict(loops=len(samples), max_us=max(samples), avg_us=sum(samples) // len(samples),
                buckets={f"{k}-{k+1}ms": bins[k] for k in sorted(bins)})


COLLECTORS = {
    "fio": _collect_fio,
    "iperf3": _collect_iperf3,
}


def collect(name, target):
    def run(*argv):
        return subprocess.check_output(argv, text=True, timeout=180)

    fn = COLLECTORS.get(name)
    if fn is not None:
        return fn(run, target)
    return _collect_samples(run, name, target)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("demo", choices=["ipcbench", "context-switch", "irq-latency",
                                         "fio", "iperf3"])
    parser.add_argument("target", help="sample launcher, existing fio file, or iperf3 server")
    parser.add_argument("--environment", required=True)
    parser.add_argument("--station", type=int, required=True)
    args = parser.parse_args()
    result = collect(args.demo, args.target)
    if any(not math.isfinite(v) or v <= 0 for k, v in result.items() if k.endswith("_per_second")):
        parser.error("invalid throughput")
    print(json.dumps(dict(station=args.station, date=datetime.now(timezone.utc).date().isoformat(),
                          environment=args.environment, demo=args.demo, **result)))


if __name__ == "__main__":
    main()
