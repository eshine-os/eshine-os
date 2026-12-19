#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Validate eshine-os commit messages (hook + CI share this file).

Real semantics:
  Model: <model>            primary model, if any (one line)
  Assisted-by: <model>      additional model that actually contributed
  Reviewed-by: <reviewer>   only after a real review; requires Review-Ref
                            (optional on --external-pr)
  Review-Ref: website:documents/docs/reviews/<file>.md (or legacy docs/reviews/<file>.md)
  Signed-off-by: Name <email@domain>   mandatory DCO sign-off, last line

The legacy uniform four-line AI block is rejected on new commits. Set
ALLOW_HISTORICAL_TRAILERS=1 for history rewrites/cherry-picks.
Set ALLOW_NO_MODEL=1 for a genuinely human-only commit.
Pass --external-pr (or ALLOW_EXTERNAL_PR=1) for external pull requests.
Pass --strict-maintainer (or ESHINE_STRICT_MAINTAINER=1) to enforce the
maintainer's own Signed-off-by identity.

Usage:
  scripts/check-commit-msg.py --file .git/COMMIT_EDITMSG
  scripts/check-commit-msg.py --range BASE..HEAD
  scripts/check-commit-msg.py --external-pr --range BASE..HEAD
"""
import argparse
import os
import re
import subprocess
import sys
from pathlib import Path

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MAINTAINER_SOB = 'Julian Chu <rootuliux@gmail.com>'
MAINTAINER_EMAIL = 'rootuliux@gmail.com'
SIGN = 'Signed-off-by: ' + MAINTAINER_SOB
DCO_IDENTITY_RE = re.compile(r'^[^<>]+ <[^<>@ ]+@[^<> ]+\.[^<> ]+>$')
SUBJECT_RE = re.compile(r'^[a-z][a-z0-9._+/-]*: .+$')
TRAILER_RE = re.compile(r'^([A-Za-z][A-Za-z0-9-]*):[ \t]*(.+)$')
REVIEW_REF_RE = re.compile(r'^docs/reviews/[A-Za-z0-9._/-]+\.md$')
WEBSITE_REVIEW_REF_RE = re.compile(
    r'^website:(documents/docs/reviews/[A-Za-z0-9._/-]+\.md)$'
)
URL_REVIEW_REF_RE = re.compile(
    r'^https://github\.com/eshine-os/eshine-os/blob/website/'
    r'(documents/docs/reviews/[A-Za-z0-9._/-]+\.md)$'
)

ALLOWED_KEYS = {
    'Signed-off-by', 'Model', 'Assisted-by', 'Reviewed-by', 'Review-Ref',
    'Co-Authored-By', 'Reported-by', 'Tested-by', 'Acked-by', 'Fixes',
    'Closes', 'Link',
}
MODELS = {
    'claude code', 'claude',
    'claude-opus-5.5', 'claude-fable-5.1', 'claude-sonnet-5.5',
    'claude-haiku-5.5', 'glm-5.3', 'deepseek-v4.1-flash', 'deepseek-v4',
    'qwen3.8-max', 'qwen4-max', 'gemini-4-neon', 'gemini-4-flash',
    'gemini-4-carbon', 'antigravity', 'codex', 'gpt-6.2-sol',
    'gpt-6.2-astra', 'gpt-6.3-astra',
}
BANNED_VALUES = {'', 'tbd', 'n/a', 'na', 'unknown', 'none'}


def fail(msg):
    print('commit-msg: ' + msg, file=sys.stderr)
    return 1


def identity_name(value):
    """Return lowercased display name from 'Name <email>' or bare name."""
    return value.split('<', 1)[0].strip().lower()


def parse_trailers(lines, errors):
    """Return (body_lines, [(key, value), ...]) for the final paragraph."""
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
    body = lines[:start]
    if start > 0 and start == end:
        errors.append('no trailer block (Signed-off-by is mandatory)')
    if start > 0 and lines[start - 1].strip():
        errors.append('missing blank line before trailer block')
    return body, trailers


def check_review_ref(ref, commit=None, *, staged=False):
    if '..' in ref:
        return 'Review-Ref must not contain "..": ' + ref

    m_web = WEBSITE_REVIEW_REF_RE.match(ref) or URL_REVIEW_REF_RE.match(ref)
    if m_web:
        doc_path = m_web.group(1)
        if Path(doc_path).stem.lower() in {'template', 'readme'}:
            return 'Review-Ref must point to a completed review: ' + ref
        has_local_website_ref = False
        content = None
        for branch in ('website', 'origin/website'):
            chk = subprocess.run(
                ['git', '-C', REPO, 'rev-parse', '--verify', '--quiet', branch],
                capture_output=True, text=True,
            )
            if chk.returncode != 0:
                continue
            has_local_website_ref = True
            r = subprocess.run(
                ['git', '-C', REPO, 'show', branch + ':' + doc_path],
                capture_output=True, text=True, errors='replace',
            )
            if r.returncode == 0:
                content = r.stdout
                break
        if content is None:
            if has_local_website_ref:
                return 'Review-Ref not found on website branch: ' + ref
            return None
    elif REVIEW_REF_RE.match(ref):
        if Path(ref).stem.lower() in {'template', 'readme'}:
            return 'Review-Ref must point to a completed review: ' + ref
        if commit is not None or staged:
            revision = commit or ''
            r = subprocess.run(['git', '-C', REPO, 'show', revision + ':' + ref],
                               capture_output=True, text=True, errors='replace')
            if r.returncode != 0:
                location = 'commit ' + commit[:7] if commit else 'the index'
                return 'Review-Ref not in %s: %s' % (location, ref)
            content = r.stdout
        else:
            try:
                content = (Path(REPO) / ref).read_text(encoding='utf-8', errors='replace')
            except OSError:
                return 'Review-Ref file does not exist: ' + ref
    else:
        return ('Review-Ref must be website:documents/docs/reviews/<name>.md, '
                'its GitHub website URL, or legacy docs/reviews/<name>.md')

    scope = re.search(r'^- Scope:[ \t]*(\S[^\n]*)$', content, re.MULTILINE)
    if not scope or scope[1].startswith('<') or scope[1].strip().lower() in BANNED_VALUES:
        return 'Review-Ref must record the reviewed scope: ' + ref
    verdict = re.search(r'^## Verdict[ \t]*\n[ \t\n]*([^\n]+)', content, re.MULTILINE)
    if not verdict or not re.match(r'^\**pass(?:-with-notes)?(?=$|[\s.*,:])',
                                   verdict[1].strip(), re.IGNORECASE):
        return 'Review-Ref must record a passing verdict: ' + ref
    return None


def is_external_commit(values, commit, *, strict_maintainer):
    """Return True when the commit belongs to an external contributor."""
    if strict_maintainer:
        return False
    sobs = values.get('Signed-off-by', [])
    if sobs and any(sob != MAINTAINER_SOB for sob in sobs):
        return True
    if commit is not None:
        r = subprocess.run(
            ['git', '-C', REPO, 'show', '-s', '--format=%ae', commit],
            capture_output=True, text=True,
        )
        author_email = r.stdout.strip().lower()
        if author_email and author_email != MAINTAINER_EMAIL and \
                MAINTAINER_SOB not in sobs:
            return True
    return False


def validate(message, commit=None, *, staged=False,
             external_pr=False, strict_maintainer=False):
    text = message.replace('\r\n', '\n').rstrip('\n')
    lines = text.split('\n')
    if not lines or not lines[0].strip():
        return ['empty subject']
    subject = lines[0]
    trailer_errors = []
    body, trailers = parse_trailers(lines, trailer_errors)

    counts = {}
    values = {}
    for key, value in trailers:
        counts[key] = counts.get(key, 0) + 1
        values.setdefault(key, []).append(value)

    relaxed = (not strict_maintainer) and (
        external_pr or is_external_commit(
            values, commit, strict_maintainer=strict_maintainer
        )
    )

    errors = []
    if relaxed:
        sobs = values.get('Signed-off-by', [])
        if not sobs:
            errors.append(
                'missing DCO sign-off (run "git commit --amend -s" or add '
                '"Signed-off-by: Your Name <you@domain.com>")'
            )
        for sob in sobs:
            if sob.strip().lower() in BANNED_VALUES:
                errors.append('empty/placeholder value for Signed-off-by')
            elif 'example.com' in sob:
                errors.append('example.com address is not a real identity')
            elif not DCO_IDENTITY_RE.match(sob):
                errors.append(
                    'Signed-off-by must be "Name <email@domain>": ' + sob
                )
        return errors

    if not message.isascii():
        errors.append('message must be ASCII only')
    if len(subject.encode()) > 72:
        errors.append('subject exceeds 72 bytes')
    if not SUBJECT_RE.match(subject):
        errors.append('subject must be "subsystem: summary"')
    if subject.rstrip().endswith('.'):
        errors.append('subject must not end with a period')
    errors.extend(trailer_errors)

    # A trailer-looking attribution line buried in the body is almost always
    # a copied legacy block; reject it so attribution stays in the trailer
    # paragraph. Other kernel trailers (Fixes:, Link:, ...) may legitimately
    # appear in prose and are not policed here.
    attribution = {'Model', 'Assisted-by', 'Reviewed-by', 'Review-Ref',
                   'Co-Authored-By'}
    for line in body[1:]:
        m = TRAILER_RE.match(line.strip())
        if m and m.group(1) in attribution:
            errors.append('trailer-like line outside final trailer block: '
                          + m.group(1))
            break

    for key, value in trailers:
        if key not in ALLOWED_KEYS:
            errors.append('unknown trailer key: ' + key)
            continue
        if value.strip().lower() in BANNED_VALUES:
            errors.append('empty/placeholder value for ' + key)
        if 'example.com' in value:
            errors.append('example.com address is not a real identity')

    if counts.get('Signed-off-by', 0) != 1:
        errors.append('exactly one Signed-off-by is required')
    if trailers and trailers[-1][0] != 'Signed-off-by':
        errors.append('Signed-off-by must be the final trailer line')
    if 'Signed-off-by' in values:
        sob = values['Signed-off-by'][0]
        if strict_maintainer:
            if sob != MAINTAINER_SOB:
                errors.append('Signed-off-by must be: ' + SIGN)
        elif not DCO_IDENTITY_RE.match(sob):
            errors.append('Signed-off-by must be "Name <email@domain>": ' + sob)

    if counts.get('Model', 0) > 1:
        errors.append('at most one Model trailer')
    if counts.get('Review-Ref', 0) > 1:
        errors.append('at most one Review-Ref trailer')

    historical = bool(os.environ.get('ALLOW_HISTORICAL_TRAILERS'))
    if not os.environ.get('ALLOW_NO_MODEL') and not historical and not external_pr:
        if counts.get('Model', 0) != 1:
            errors.append('exactly one Model trailer is required '
                          '(set ALLOW_NO_MODEL=1 for a human-only commit)')

    if not historical:
        for value in values.get('Model', []):
            if '<' in value or value.strip().lower() not in MODELS:
                errors.append('Model value not on the allowlist: ' + value)

    for key in ('Assisted-by', 'Co-Authored-By', 'Reviewed-by'):
        for value in values.get(key, []):
            name = identity_name(value)
            if '<' in value:
                if name not in MODELS:
                    # human co-author/reviewer is allowed
                    if not re.match(r'^[^<>]+ <[^<>@ ]+@[^<> ]+>$', value):
                        errors.append('bad %s identity: %s' % (key, value))
            elif name not in MODELS:
                errors.append('%s value not on the allowlist: %s'
                              % (key, value))

    if not os.environ.get('ALLOW_HISTORICAL_TRAILERS'):
        for value in values.get('Co-Authored-By', []):
            if identity_name(value) in MODELS:
                errors.append('Co-Authored-By is for human co-authors; '
                              'use Assisted-by for models')

    if counts.get('Reviewed-by', 0) and not historical:
        if not external_pr and counts.get('Review-Ref', 0) != 1:
            errors.append('Reviewed-by requires exactly one Review-Ref')
        elif counts.get('Review-Ref', 0) == 1:
            err = check_review_ref(values['Review-Ref'][0], commit, staged=staged)
            if err:
                errors.append(err)

    if not historical:
        names = {identity_name(v) for v in
                 values.get('Co-Authored-By', [])}
        if {'claude code', 'glm-5.3'} <= names and \
                {'deepseek-v4.1-flash'} <= {identity_name(v) for v in
                                            values.get('Reviewed-by', [])} and \
                counts.get('Model', 0) == 0:
            errors.append('legacy four-line AI template detected; list only '
                          'actual participants (Model/Assisted-by/Reviewed-by)')

    return errors


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--file')
    ap.add_argument('--range')
    ap.add_argument('--message-stdin', action='store_true')
    ap.add_argument('--staged', action='store_true',
                    help='read review evidence from the Git index')
    ap.add_argument('--external-pr', action='store_true',
                    help='allow external PRs without Model/Review-Ref trailers')
    ap.add_argument('--strict-maintainer', action='store_true',
                    help='require the maintainer Signed-off-by identity')
    args = ap.parse_args()

    external_pr = args.external_pr or bool(os.environ.get('ALLOW_EXTERNAL_PR'))
    strict_maintainer = args.strict_maintainer or bool(
        os.environ.get('ESHINE_STRICT_MAINTAINER')
    )

    if args.range:
        r = subprocess.run(['git', '-C', REPO, 'rev-list', '--no-merges',
                            args.range], capture_output=True, text=True)
        if r.returncode != 0:
            return fail('bad range %s: %s' % (args.range, r.stderr.strip()))
        bad = 0
        for sha in r.stdout.split():
            msg = subprocess.run(['git', '-C', REPO, 'show', '-s',
                                  '--format=%B', sha],
                                 capture_output=True, text=True).stdout
            errs = validate(msg, commit=sha, external_pr=external_pr,
                            strict_maintainer=strict_maintainer)
            if errs:
                bad += 1
                print('%s: %s' % (sha[:7], '; '.join(errs)),
                      file=sys.stderr)
        if bad:
            print('commit-msg: %d commit(s) failed' % bad, file=sys.stderr)
            return 1
        print('commit-msg: range ok (%d commits)' %
              len(r.stdout.split()))
        return 0

    if args.file:
        with open(args.file, encoding='utf-8', errors='replace') as f:
            msg = f.read()
    elif args.message_stdin:
        msg = sys.stdin.read()
    else:
        msg = sys.stdin.read()

    # Strip git comment lines in commit-editmsg files.
    msg = '\n'.join(line for line in msg.split('\n')
                    if not line.startswith('#'))
    errs = validate(msg, staged=args.staged, external_pr=external_pr,
                    strict_maintainer=strict_maintainer)
    if errs:
        for e in errs:
            print('commit-msg: ' + e, file=sys.stderr)
        print('\nExpected trailer block (real semantics):\n'
              'Model: <primary model>      # maintainer/AI commits\n'
              'Assisted-by: <model>        # only if actually involved\n'
              'Reviewed-by: <reviewer>     # only after a real review\n'
              'Review-Ref: website:documents/docs/reviews/<file>.md\n'
              'Signed-off-by: Your Name <you@domain.com>',
              file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
