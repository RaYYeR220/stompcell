#!/usr/bin/env python3
"""HTTP bridge between the browser editor and Stompcell's control files.

Runs on the QNX target as an unprivileged process. It only reads and writes
/dev/stompcell/* (served by stompcell-ctl); it never touches audio devices.

  GET  /api/status            engine snapshot (JSON)
  GET  /api/stream            the same snapshot every 100 ms (server-sent events)
  GET  /api/audio.wav         the engine's output, live (loop mode), as an endless WAV
  GET  /api/preset            the preset in key = value form
  POST /api/param/<key>       body: the new value          (e.g. reverb.mix)
  POST /api/cell/<stage>      body: kill|crash|hang|late|garbage|heal
  GET  /                      the editor (static files from --web)
"""
import argparse
import json
import os
import re
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

ROOT = "/dev/stompcell"
STAGES = ("gate", "amp", "cab", "delay", "reverb")
KEY_RE = re.compile(r"^[a-z]+(\.[a-z_]+)?$")
CELL_CMDS = {"kill", "crash", "hang", "late", "garbage", "heal"}
TYPES = {".html": "text/html; charset=utf-8", ".js": "text/javascript", ".css": "text/css",
         ".svg": "image/svg+xml", ".json": "application/json", ".wav": "audio/wav",
         ".mp3": "audio/mpeg", ".woff2": "font/woff2", ".png": "image/png"}
RANGE_RE = re.compile(r"^bytes=(\d+)-(\d*)$")


def read(path):
    with open(path, "r") as f:
        return f.read()


def write(path, text):
    with open(path, "w") as f:
        f.write(text)


class Handler(BaseHTTPRequestHandler):
    server_version = "stompcell-bridge"
    web_root = None

    def log_message(self, fmt, *args):  # quiet
        pass

    def _send(self, code, body, ctype="application/json"):
        data = body.encode() if isinstance(body, str) else body
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(data)

    def do_OPTIONS(self):
        self.send_response(204)
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Access-Control-Allow-Methods", "GET, POST, OPTIONS")
        self.send_header("Access-Control-Allow-Headers", "Content-Type")
        self.end_headers()

    def do_GET(self):
        try:
            if self.path == "/api/status":
                return self._send(200, read(ROOT + "/status"))
            if self.path == "/api/preset":
                return self._send(200, read(ROOT + "/preset"), "text/plain")
            if self.path == "/api/trace":
                return self._send(200, read(ROOT + "/trace"), "text/csv")
            if self.path == "/api/stream":
                return self._stream()
            if self.path.split("?")[0] == "/api/audio.wav":
                return self._audio()
            return self._static()
        except OSError as e:
            return self._send(503, json.dumps({"error": str(e)}))

    def _stream(self):
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Cache-Control", "no-store")
        self.send_header("Access-Control-Allow-Origin", "*")
        self.end_headers()
        try:
            while True:
                status = read(ROOT + "/status").strip()
                self.wfile.write(b"data: " + status.encode() + b"\n\n")
                self.wfile.flush()
                time.sleep(0.1)
        except (BrokenPipeError, ConnectionResetError, OSError):
            return

    def _audio(self):
        """The engine's output, live, as an endless 48 kHz mono WAV stream."""
        self.send_response(200)
        self.send_header("Content-Type", "audio/wav")
        self.send_header("Cache-Control", "no-store")
        self.send_header("Access-Control-Allow-Origin", "*")
        self.end_headers()
        rate, size = 48000, 0x7FFFFFF0
        header = (b"RIFF" + (size + 36).to_bytes(4, "little") + b"WAVEfmt " + (16).to_bytes(4, "little")
                  + (1).to_bytes(2, "little") + (1).to_bytes(2, "little") + rate.to_bytes(4, "little")
                  + (rate * 2).to_bytes(4, "little") + (2).to_bytes(2, "little") + (16).to_bytes(2, "little")
                  + b"data" + size.to_bytes(4, "little"))
        try:
            self.wfile.write(header)
            with open(ROOT + "/pcm", "rb", buffering=0) as pcm:
                while True:
                    chunk = pcm.read(9600)
                    if chunk:
                        self.wfile.write(chunk)
                        self.wfile.flush()
                    else:
                        time.sleep(0.02)
        except (BrokenPipeError, ConnectionResetError, OSError):
            return

    def _static(self):
        if not self.web_root:
            return self._send(404, '{"error":"no editor installed"}')
        rel = self.path.split("?")[0].lstrip("/") or "index.html"
        full = os.path.realpath(os.path.join(self.web_root, rel))
        if os.path.isdir(full):
            full = os.path.join(full, "index.html")
        if not full.startswith(os.path.realpath(self.web_root)) or not os.path.isfile(full):
            return self._send(404, '{"error":"not found"}')
        with open(full, "rb") as f:
            data = f.read()
        ctype = TYPES.get(os.path.splitext(full)[1], "application/octet-stream")
        m = RANGE_RE.match(self.headers.get("Range") or "")
        if m and int(m.group(1)) < len(data):
            # byte ranges let the browser seek in the recorded audio
            start = int(m.group(1))
            end = min(int(m.group(2)) if m.group(2) else len(data) - 1, len(data) - 1)
            part = data[start:end + 1]
            self.send_response(206)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Range", f"bytes {start}-{end}/{len(data)}")
            self.send_header("Content-Length", str(len(part)))
            self.send_header("Accept-Ranges", "bytes")
            self.end_headers()
            self.wfile.write(part)
            return None
        return self._send(200, data, ctype)

    def do_POST(self):
        length = int(self.headers.get("Content-Length") or 0)
        if length > 4096:
            return self._send(413, '{"error":"too large"}')
        body = self.rfile.read(length).decode(errors="replace").strip()
        parts = self.path.strip("/").split("/")
        try:
            if len(parts) == 3 and parts[:2] == ["api", "param"] and KEY_RE.match(parts[2]):
                write(f"{ROOT}/param/{parts[2]}", body + "\n")
                return self._send(200, json.dumps({"ok": True, parts[2]: body}))
            if len(parts) == 3 and parts[:2] == ["api", "cell"] and parts[2] in STAGES and body in CELL_CMDS:
                write(f"{ROOT}/cell/{parts[2]}", body + "\n")
                return self._send(200, json.dumps({"ok": True, "stage": parts[2], "command": body}))
            return self._send(400, '{"error":"bad request"}')
        except OSError as e:
            return self._send(422, json.dumps({"error": str(e)}))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--web", default=None, help="directory with the editor's static files")
    args = ap.parse_args()
    Handler.web_root = args.web
    ThreadingHTTPServer(("0.0.0.0", args.port), Handler).serve_forever()


if __name__ == "__main__":
    main()
