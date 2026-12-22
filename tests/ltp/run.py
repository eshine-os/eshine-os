# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Run a fixed subset through a VM0 launcher preserving PTS exit codes."""
import argparse
import json
from pathlib import Path
import subprocess

STATUS = {0: "PASS", 1: "FAIL", 2: "UNRESOLVED", 4: "UNSUPPORTED", 5: "UNTESTED"}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--list", action="store_true")
    parser.add_argument("--case", help="single manifest ID")
    parser.add_argument("launcher", nargs="?")
    args = parser.parse_args()
    cases = [s for s in Path(__file__).with_name("cases.txt").read_text().splitlines()
             if s and not s.startswith("#")]
    if not 50 <= len(cases) <= 100 or len(set(cases)) != len(cases):
        parser.error("invalid subset size or duplicate IDs")
    if args.case and args.case not in cases:
        parser.error("unknown case")
    if not args.list and not args.launcher:
        parser.error("VM0 launcher required")
    failed = False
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
        print(json.dumps(dict(case=case, status=status, exit_code=rc, output=output)), flush=True)
        failed |= status != "PASS"
    return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())
