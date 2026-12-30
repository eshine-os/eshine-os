# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
import re
import socket
import sys
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

payload_path, log_path = sys.argv[1:]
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

        if self.path == "/locked/sample.bin":
            print("entered", flush=True)
            if sys.stdin.readline().strip() == "release":
                self._send_bytes(DATA)
            return

        if self.path == "/fail/sample.bin":
            self._send_bytes(b"server error\n", status=500)
            return

        if self.path == "/missing/sample.bin":
            self._send_bytes(b"not found\n", status=404)
            return

        if self.path in ("/bad/sample.bin", "/mirror/sample.bin"):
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
with socket.socket() as unused:
    unused.bind(("127.0.0.1", 0))
    print(srv.server_address[1], unused.getsockname()[1], flush=True)
    srv.serve_forever()
