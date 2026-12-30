# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Collect latency samples or run a read-only VM2 throughput benchmark."""
import argparse
from collections import Counter
from datetime import datetime, timezone
import json
import math
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from percentiles import rank


def rate(value):
    if type(value) not in (int, float) or not math.isfinite(value) or value <= 0:
        raise ValueError("invalid throughput")
    return value


def _collect_fio(run, target):
    path = Path(target)
    if not path.is_file() or path.stat().st_size < 64 * 1024**2:
        raise ValueError("fio requires an existing regular file of at least 64 MiB")
    with path.open("rb"):
        pass
    data = json.loads(run("fio", "--readonly", "--allow_file_create=0", "--name=read", "--rw=read",
                          "--filename=" + target, "--size=64m", "--output-format=json"))
    job, = data["jobs"]
    if job["error"] != 0 or job["read"]["io_bytes"] != 64 * 1024**2:
        raise ValueError("fio job failed")
    return {"bytes_per_second": rate(job["read"]["bw_bytes"])}


def _collect_iperf3(run, target):
    data = json.loads(run("iperf3", "-c", target, "-J"))
    return {"bits_per_second": rate(data["end"]["sum_received"]["bits_per_second"])}


def _collect_samples(run, name, target):
    samples = [int(s) for s in run(target, name).splitlines()]
    if not samples or min(samples) < 0:
        raise ValueError("expected nonnegative integer microsecond samples")
    bins = Counter(x // 1000 for x in samples)
    samples.sort()
    return dict(min_us=samples[0], p50_us=rank(samples, 50), p95_us=rank(samples, 95),
                p99_us=rank(samples, 99), loops=len(samples), max_us=max(samples), avg_us=sum(samples) // len(samples),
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
    try:
        result = collect(args.demo, args.target)
    except (ValueError, KeyError, TypeError, OSError, OverflowError, subprocess.SubprocessError) as exc:
        parser.error(f"{args.demo}: {exc}")
    print(json.dumps(dict(station=args.station, date=datetime.now(timezone.utc).date().isoformat(),
                          environment=args.environment, demo=args.demo, **result)))


if __name__ == "__main__":
    main()
