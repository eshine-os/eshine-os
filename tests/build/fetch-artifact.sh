#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
# Exercise fetch_artifact offline against a local HTTP fixture server.
set -euo pipefail
REPO="$(cd "$(dirname "$0")/../.." && pwd)"
work="${ESHINE_WORK:-$REPO/.work}"
mkdir -p "$work/tmp"
tmp=$(mktemp -d "$(realpath "$work/tmp")/fetch-test-XXXXXXXX")
srv_pid=""
cleanup() {
    if [ -n "$srv_pid" ]; then
        kill "$srv_pid" 2>/dev/null || true
        wait "$srv_pid" 2>/dev/null || true
    fi
    rm -rf "$tmp"
}
trap cleanup EXIT

payload="$tmp/payload.bin"
python3 - "$payload" <<'PY'
import sys
data = (b"eshine-fetch-fixture-0123456789abcdef\n" * 600)
with open(sys.argv[1], "wb") as f:
    f.write(data)
PY
expected_sha=$(sha256sum "$payload" | awk '{print $1}')
payload_len=$(stat -c %s "$payload")
half_len=$((payload_len / 2))

req_log="$tmp/requests.log"
: > "$req_log"
coproc HTTP { exec python3 "$REPO/tests/build/http_fixture.py" "$payload" "$req_log"; }
srv_pid=$HTTP_PID
read -r -t 10 port dead_port <&"${HTTP[0]}"
base="http://127.0.0.1:$port"

write_manifest() {
    local path="$1" primary="$2"
    shift 2
    python3 - "$path" "$primary" "$expected_sha" "$@" <<'PY'
import json, sys
path, primary, sha, mirrors = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4:]
doc = {
    "sample": {
        "version": "1.0",
        "url": primary,
        "mirrors": mirrors,
        "sha256": sha,
        "archive": "sample.bin",
    }
}
with open(path, "w", encoding="utf-8") as f:
    json.dump(doc, f, indent=2)
PY
}

run_fetch() {
    local manifest="$1" dst="$2"
    shift 2
    env -u http_proxy -u https_proxy -u HTTP_PROXY -u HTTPS_PROXY \
        -u all_proxy -u ALL_PROXY -u no_proxy -u NO_PROXY \
        ESHINE_ARTIFACTS_JSON="$manifest" ESHINE_FETCH_PROGRESS=none \
        bash -c 'set -euo pipefail; REPO="$1"; . "$REPO/scripts/lib/fetch-artifact.sh"; shift; fetch_artifact sample "$@"' \
        _ "$REPO" "$dst" "$@"
}

verify_file() {
    local path="$1"
    [ -f "$path" ] || { echo "FAIL: missing output $path" >&2; exit 1; }
    [ ! -e "${path}.part" ] || { echo "FAIL: leftover part file ${path}.part" >&2; exit 1; }
    cmp -s "$payload" "$path" || { echo "FAIL: payload mismatch for $path" >&2; exit 1; }
}

# 1. dst cache hit skips network and cleans stale .part.
: > "$req_log"
write_manifest "$tmp/m1.json" "$base/ok/sample.bin"
cp "$payload" "$tmp/dst1.bin"
echo "stale" > "$tmp/dst1.bin.part"
run_fetch "$tmp/m1.json" "$tmp/dst1.bin" 2>"$tmp/err1.log"
verify_file "$tmp/dst1.bin"
[ ! -s "$req_log" ] || { echo "FAIL: case 1 hit network unexpectedly" >&2; cat "$req_log" >&2; exit 1; }
grep -qF "cached:" "$tmp/err1.log"

# 2. cache_candidate hit copies and verifies.
: > "$req_log"
cp "$payload" "$tmp/cand.bin"
run_fetch "$tmp/m1.json" "$tmp/dst2.bin" "$tmp/cand.bin" 2>"$tmp/err2.log"
verify_file "$tmp/dst2.bin"
[ ! -s "$req_log" ] || { echo "FAIL: case 2 hit network unexpectedly" >&2; exit 1; }
grep -qF "reused:" "$tmp/err2.log"

# 3. Primary 500 falls back to mirror.
: > "$req_log"
write_manifest "$tmp/m3.json" "$base/fail/sample.bin" "$base/ok/sample.bin"
run_fetch "$tmp/m3.json" "$tmp/dst3.bin" 2>"$tmp/err3.log"
verify_file "$tmp/dst3.bin"
grep -qF "/fail/sample.bin" "$req_log"
grep -qF "/ok/sample.bin" "$req_log"
grep -qF "[1/2]" "$tmp/err3.log"
grep -qF "[2/2]" "$tmp/err3.log"

# 4. Slow primary triggers speed-limit fallback quickly.
: > "$req_log"
write_manifest "$tmp/m4.json" "$base/slow/sample.bin" "$base/ok/sample.bin"
start_ts=$(date +%s)
ESHINE_FETCH_SPEED_LIMIT=65536 ESHINE_FETCH_SPEED_TIME=1 \
    run_fetch "$tmp/m4.json" "$tmp/dst4.bin" 2>"$tmp/err4.log"
elapsed=$(( $(date +%s) - start_ts ))
verify_file "$tmp/dst4.bin"
grep -qF "/slow/sample.bin" "$req_log"
grep -qF "/ok/sample.bin" "$req_log"
[ "$elapsed" -lt 10 ] || { echo "FAIL: case 4 took ${elapsed}s (expected fast fallback)" >&2; exit 1; }

# 5. Resume from partial .part; 404 on first mirror must keep .part intact.
: > "$req_log"
write_manifest "$tmp/m5.json" "$base/missing/sample.bin" "$base/ok/sample.bin"
head -c "$half_len" "$payload" > "$tmp/dst5.bin.part"
run_fetch "$tmp/m5.json" "$tmp/dst5.bin" 2>"$tmp/err5.log"
verify_file "$tmp/dst5.bin"
grep -qF "resuming from ${half_len} bytes" "$tmp/err5.log"
grep -qF "/ok/sample.bin Range=bytes=${half_len}-" "$req_log"

# 6. Oversized .part gets 416, clears .part, and retries from byte 0.
: > "$req_log"
write_manifest "$tmp/m6.json" "$base/ok/sample.bin"
cat "$payload" "$payload" > "$tmp/dst6.bin.part"
run_fetch "$tmp/m6.json" "$tmp/dst6.bin" 2>"$tmp/err6.log"
verify_file "$tmp/dst6.bin"
grep -qF "range rejected" "$tmp/err6.log"
grep -qF "/ok/sample.bin Range=" "$req_log"

# 7. Bad checksum mirror discards dirty .part and falls back cleanly.
: > "$req_log"
write_manifest "$tmp/m7.json" "$base/bad/sample.bin" "$base/ok/sample.bin"
run_fetch "$tmp/m7.json" "$tmp/dst7.bin" 2>"$tmp/err7.log"
verify_file "$tmp/dst7.bin"
grep -qF "sha256 mismatch" "$tmp/err7.log"

# 8. ESHINE_FETCH_MIRROR takes priority over primary URL.
: > "$req_log"
write_manifest "$tmp/m8.json" "$base/fail/sample.bin" "$base/ok/sample.bin"
ESHINE_FETCH_MIRROR="$base/mirror" \
    run_fetch "$tmp/m8.json" "$tmp/dst8.bin" 2>"$tmp/err8.log"
verify_file "$tmp/dst8.bin"
head -n 1 "$req_log" | grep -qF "/mirror/sample.bin"
! grep -qF "/fail/sample.bin" "$req_log"

# 9a. Last fallback source is NOT killed by speed-limit.
: > "$req_log"
write_manifest "$tmp/m9a.json" "$base/lastslow/sample.bin"
ESHINE_FETCH_SPEED_LIMIT=100000000 ESHINE_FETCH_SPEED_TIME=1 \
    run_fetch "$tmp/m9a.json" "$tmp/dst9a.bin" 2>"$tmp/err9a.log"
verify_file "$tmp/dst9a.bin"

# 9b. ESHINE_PROXY is used on first attempt and errors remain visible (no direct fallback).
: > "$req_log"
write_manifest "$tmp/m9b.json" "$base/ok/sample.bin"
if ESHINE_PROXY="http://127.0.0.1:${dead_port}" ESHINE_FETCH_CONNECT_TIMEOUT=2 \
    run_fetch "$tmp/m9b.json" "$tmp/dst9b.bin" 2>"$tmp/err9b.log"; then
    echo "FAIL: case 9b unexpectedly succeeded despite dead proxy" >&2
    exit 1
fi
[ ! -s "$req_log" ] || { echo "FAIL: case 9b bypassed ESHINE_PROXY" >&2; cat "$req_log" >&2; exit 1; }
grep -qF "curl:" "$tmp/err9b.log"
grep -qF "via ESHINE_PROXY" "$tmp/err9b.log"
grep -qF "the pinned container runs with --network none" "$tmp/err9b.log"

# A failed refresh must never publish bad bytes or accept a damaged cache.
echo damaged > "$tmp/cache"
write_manifest "$tmp/bad.json" "$base/bad/sample.bin" "$base/mirror/sample.bin"
if run_fetch "$tmp/bad.json" "$tmp/cache" 2>"$tmp/bad.log"; then exit 1; fi
test "$(grep -cF 'sha256 mismatch' "$tmp/bad.log")" -eq 2
grep -qx damaged "$tmp/cache"
test ! -e "$tmp/cache.part"
dead="http://127.0.0.1:$dead_port"
write_manifest "$tmp/dead.json" "$dead/a" "$dead/b"
if run_fetch "$tmp/dead.json" "$tmp/absent" 2>"$tmp/dead.log"; then exit 1; fi
grep -qF '[2/2]' "$tmp/dead.log"
test ! -e "$tmp/absent"

# Hold the first response until a competitor reaches the destination lock.
: > "$req_log"
write_manifest "$tmp/shared.json" "$base/locked/sample.bin"
run_fetch "$tmp/shared.json" "$tmp/shared" 2>"$tmp/first.log" &
first=$!
read -r -t 10 event <&"${HTTP[0]}"
test "$event" = entered
mkfifo "$tmp/contender"
exec 8<>"$tmp/contender"
(
    flock() {
        command flock -n 9 && exit 1
        echo blocked >&8
        command flock "$@"
    }
    export -f flock
    run_fetch "$tmp/shared.json" "$tmp/shared" 2>"$tmp/second.log"
) &
second=$!
read -r -t 10 event <&8
test "$event" = blocked
echo release >&"${HTTP[1]}"
wait "$first"
wait "$second"
verify_file "$tmp/shared"
test "$(wc -l < "$req_log")" -eq 1

echo 'fetch-artifact: PASS'
