# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Run a fixed subset through a VM0 launcher preserving PTS exit codes."""
import argparse
from collections import Counter
import hashlib
import re
import sys
import json
from pathlib import Path
import subprocess

STATUS = {0: "PASS", 1: "FAIL", 2: "UNRESOLVED", 4: "UNSUPPORTED", 5: "UNTESTED"}


def manifest(raw):
    cases = [s for s in raw.decode().splitlines() if s and not s.startswith("#")]
    if not 50 <= len(cases) <= 100 or len(set(cases)) != len(cases):
        raise ValueError("invalid subset size or duplicate IDs")
    for case in cases:
        if not re.fullmatch(r"[a-z0-9_]+/[0-9]+-[0-9]+", case):
            raise ValueError(f"invalid case ID: {case!r}")
    return cases


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--list", action="store_true")
    parser.add_argument("--case", help="single manifest ID")
    parser.add_argument("launcher", nargs="?")
    for key in ("ltp-revision", "vm-commit", "environment", "build-id"):
        parser.add_argument("--" + key)
    args = parser.parse_args()
    try:
        raw = Path(__file__).with_name("cases.txt").read_bytes()
        cases = manifest(raw)
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
    if args.case and args.case not in cases:
        parser.error("unknown case")
    if not args.list and not args.launcher:
        parser.error("VM0 launcher required")
    counts = Counter()
    metadata = dict(ltp_revision=args.ltp_revision, vm_commit=args.vm_commit,
                    environment=args.environment, build_id=args.build_id,
                    manifest_sha256=hashlib.sha256(raw).hexdigest())
    for case in [args.case] if args.case else cases:
        if args.list:
            print(case)
            continue
        rc = None
        try:
            result = subprocess.run([args.launcher, case], timeout=120,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                text=True, errors="replace")
            output, rc = result.stdout, result.returncode
            status = STATUS.get(rc, "ERROR")
        except subprocess.TimeoutExpired as exc:
            raw = exc.output
            output = raw.decode(errors="replace") if isinstance(raw, bytes) else (raw or "")
            status = "TIMEOUT"
        except OSError as exc:
            status, output = "ERROR", str(exc)
        print(json.dumps(dict(case=case, status=status, exit_code=rc, output=output, **metadata)), flush=True)
        counts[status] += 1
    if counts:
        print(json.dumps(dict(counts=counts, total=sum(counts.values()))), file=sys.stderr)
    return int(any(status != "PASS" for status in counts))


if __name__ == "__main__":
    raise SystemExit(main())
