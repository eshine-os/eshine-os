#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Lightweight DCO check for eshine-os commits (Linux kernel convention).

Commits follow the Linux kernel message template (see .gitmessage and
CONTRIBUTING.md). This checker enforces only DCO Essentials:
  - A non-empty subject line.
  - At least one valid `Signed-off-by: Name <email@domain>` trailer.
  - Valid `Name <email@domain>` format when `Co-developed-by:` is used.

It intentionally does not require AI attribution trailers (Model:,
Assisted-by:, Review-Ref:), model allowlists, ASCII-only text, or rigid
subject formatting.

Usage:
  scripts/checks/check-commit-msg.py --file .git/COMMIT_EDITMSG
  scripts/checks/check-commit-msg.py --range BASE..HEAD
  scripts/checks/check-commit-msg.py --message-stdin
"""
import argparse
import os
import re
import subprocess
import sys

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.realpath(__file__))))
MAINTAINER_SOB = 'Julian Chu <rootuliux@gmail.com>'
SIGN = 'Signed-off-by: ' + MAINTAINER_SOB
DCO_IDENTITY_RE = re.compile(r'^[^<>]+ <[^<>@ ]+@[^<> ]+\.[^<> ]+>$')
TRAILER_RE = re.compile(r'^([A-Za-z][A-Za-z0-9-]*):[ \t]*(.+)$')
BANNED_VALUES = {'', 'tbd', 'n/a', 'na', 'unknown', 'none'}

TEMPLATE_HINT = (
    '\nExpected Linux-style commit template (see .gitmessage):\n'
    '<subsystem>: <concise imperative summary>\n\n'
    '<Explain why this change is needed and any trade-offs.>\n\n'
    'Fixes: <12-char-sha> ("<original subject>")   # optional\n'
    'Link: <URL>                                   # optional\n'
    'Reviewed-by: Name <email@domain>              # optional\n'
    'Signed-off-by: Your Name <you@domain.com>     # required (git commit -s)'
)


def fail(msg):
    print('commit-msg: ' + msg, file=sys.stderr)
    return 1


def parse_trailers(lines):
    """Return [(key, value), ...] from the final trailer paragraph."""
    end = len(lines)
    while end > 0 and not lines[end - 1].strip():
        end -= 1
    start = end
    while start > 1:          # never treat the subject line as a trailer
        m = TRAILER_RE.match(lines[start - 1].strip())
        if not m:
            break
        start -= 1
    trailers = []
    for line in lines[start:end]:
        m = TRAILER_RE.match(line.strip())
        if m:
            trailers.append((m.group(1), m.group(2).strip()))
    return trailers


def check_identity(key, value):
    if value.strip().lower() in BANNED_VALUES:
        return 'empty/placeholder value for ' + key
    if 'example.com' in value:
        return 'example.com address is not a real identity: ' + value
    if not DCO_IDENTITY_RE.match(value):
        return '%s must be "Name <email@domain>": %s' % (key, value)
    return None


def validate(message, *, strict_maintainer=False):
    text = message.replace('\r\n', '\n').rstrip('\n')
    lines = text.split('\n')
    if not lines or not lines[0].strip():
        return ['empty subject']

    trailers = parse_trailers(lines)
    values = {}
    for key, value in trailers:
        values.setdefault(key, []).append(value)

    errors = []
    sobs = values.get('Signed-off-by', [])
    if not sobs:
        errors.append(
            'missing DCO sign-off (run "git commit -s" or add '
            '"Signed-off-by: Your Name <you@domain.com>")'
        )
    else:
        for sob in sobs:
            err = check_identity('Signed-off-by', sob)
            if err:
                errors.append(err)
        if strict_maintainer and MAINTAINER_SOB not in sobs:
            errors.append('Signed-off-by must include: ' + SIGN)

    for codev in values.get('Co-developed-by', []):
        err = check_identity('Co-developed-by', codev)
        if err:
            errors.append(err)

    return errors


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--file')
    ap.add_argument('--range')
    ap.add_argument('--message-stdin', action='store_true')
    ap.add_argument('--staged', action='store_true',
                    help='accepted for CLI compatibility (unused)')
    ap.add_argument('--external-pr', action='store_true',
                    help='accepted for CLI compatibility (unused)')
    ap.add_argument('--strict-maintainer', action='store_true',
                    help='require the maintainer Signed-off-by identity')
    args = ap.parse_args()

    strict_maintainer = args.strict_maintainer or bool(
        os.environ.get('ESHINE_STRICT_MAINTAINER')
    )

    if args.range:
        r = subprocess.run(['git', '-C', REPO, 'rev-list', '--no-merges',
                            args.range], capture_output=True, text=True)
        if r.returncode != 0:
            return fail('bad range %s: %s' % (args.range, r.stderr.strip()))
        commits = r.stdout.split()
        bad = 0
        for sha in commits:
            msg = subprocess.run(['git', '-C', REPO, 'show', '-s',
                                  '--format=%B', sha],
                                 capture_output=True, text=True).stdout
            errs = validate(msg, strict_maintainer=strict_maintainer)
            if errs:
                bad += 1
                print('%s: %s' % (sha[:7], '; '.join(errs)),
                      file=sys.stderr)
        if bad:
            print('commit-msg: %d commit(s) failed' % bad, file=sys.stderr)
            return 1
        print('commit-msg: range ok (%d commits)' % len(commits))
        return 0

    if args.file:
        with open(args.file, encoding='utf-8', errors='replace') as f:
            msg = f.read()
    else:
        msg = sys.stdin.read()

    # Strip git comment lines in commit-editmsg files.
    msg = '\n'.join(line for line in msg.split('\n')
                    if not line.startswith('#'))
    errs = validate(msg, strict_maintainer=strict_maintainer)
    if errs:
        for e in errs:
            print('commit-msg: ' + e, file=sys.stderr)
        print(TEMPLATE_HINT, file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
