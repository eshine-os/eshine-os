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
ready_file="$tmp/port"
: > "$req_log"

python3 - "$payload" "$req_log" "$ready_file" <<'PY' &
import re
import sys
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

payload_path, log_path, port_path = sys.argv[1], sys.argv[2], sys.argv[3]
with open(payload_path, "rb") as f:
    DATA = f.read()
BAD_DATA = b"corrupted-" + DATA[10:]

def record(line):
    with open(log_path, "a", encoding="utf-8") as f:
        f.write(line + "\n")

class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        return

    def _send_bytes(self, body, start=0, status=200, extra_headers=None):
        self.send_response(status)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Accept-Ranges", "bytes")
        self.send_header("Content-Length", str(len(body)))
        if extra_headers:
            for k, v in extra_headers.items():
                self.send_header(k, v)
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        rng = self.headers.get("Range", "")
        record(f"{self.path} Range={rng}")

        if self.path == "/fail/sample.bin":
            self._send_bytes(b"server error\n", status=500)
            return

        if self.path == "/missing/sample.bin":
            self._send_bytes(b"not found\n", status=404)
            return

        if self.path == "/bad/sample.bin":
            self._send_bytes(BAD_DATA, status=200)
            return

        if self.path in ("/slow/sample.bin", "/lastslow/sample.bin"):
            start = 0
            status = 200
            extra = {}
            if rng:
                m = re.match(r"bytes=(\d+)-$", rng)
                if m:
                    start = int(m.group(1))
                    if start >= len(DATA):
                        self._send_bytes(b"", status=416, extra_headers={"Content-Range": f"bytes */{len(DATA)}"})
                        return
                    status = 206
                    extra["Content-Range"] = f"bytes {start}-{len(DATA) - 1}/{len(DATA)}"
            body = DATA[start:]
            self.send_response(status)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(len(body)))
            for k, v in extra.items():
                self.send_header(k, v)
            self.send_header("Connection", "close")
            self.end_headers()
            try:
                if self.path == "/slow/sample.bin":
                    pos = 0
                    while pos < len(body):
                        chunk = body[pos:pos + 256]
                        self.wfile.write(chunk)
                        self.wfile.flush()
                        pos += len(chunk)
                        time.sleep(0.5)
                else:
                    # Slow enough to trip ESHINE_FETCH_SPEED_LIMIT if enforced on last source,
                    # yet finishes within ~2.5s so the test stays fast.
                    half = len(body) // 2
                    self.wfile.write(body[:half])
                    self.wfile.flush()
                    time.sleep(2.2)
                    self.wfile.write(body[half:])
                    self.wfile.flush()
            except (BrokenPipeError, ConnectionResetError):
                return
            return

        if self.path in ("/ok/sample.bin", "/mirror/sample.bin"):
            if rng:
                m = re.match(r"bytes=(\d+)-$", rng)
                if m:
                    start = int(m.group(1))
                    if start >= len(DATA):
                        self._send_bytes(b"", status=416, extra_headers={"Content-Range": f"bytes */{len(DATA)}"})
                        return
                    self._send_bytes(
                        DATA[start:],
                        status=206,
                        extra_headers={"Content-Range": f"bytes {start}-{len(DATA) - 1}/{len(DATA)}"},
                    )
                    return
            self._send_bytes(DATA, status=200)
            return

        self._send_bytes(b"unknown\n", status=404)

srv = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
with open(port_path, "w", encoding="utf-8") as f:
    f.write(str(srv.server_address[1]))
srv.serve_forever()
PY
srv_pid=$!

for _ in $(seq 1 50); do
    if [ -s "$ready_file" ]; then break; fi
    sleep 0.1
done
[ -s "$ready_file" ] || { echo "FAIL: fixture server did not start" >&2; exit 1; }
port=$(cat "$ready_file")
base="http://127.0.0.1:${port}"

# Find an unused local port for the unreachable-proxy test.
dead_port=$(python3 - <<'PY'
import socket
with socket.socket() as s:
    s.bind(("127.0.0.1", 0))
    print(s.getsockname()[1])
PY
)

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

echo 'fetch-artifact: PASS'
