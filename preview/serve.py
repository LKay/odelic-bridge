#!/usr/bin/env python3
"""Preview the setup page without a board. The scan returns made-up lights;"""
import argparse
import json
import os
import shutil
import subprocess
import tempfile
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HERE = os.path.dirname(os.path.abspath(__file__))
DEVICES = [
    {"mac": "EC:C5:7F:00:00:01", "name": "PLT sample 1", "rssi": -55, "type": 0},
    {"mac": "EC:C5:7F:00:00:02", "name": "PLT sample 2", "rssi": -72, "type": 0},
]


def build(directory):
    compiler = os.environ.get("CXX") or shutil.which("g++") or shutil.which("clang++")
    if not compiler:
        raise SystemExit("A C++17 compiler is needed (g++ or clang++).")
    binary = os.path.join(directory, "render")
    subprocess.run([compiler, "-std=gnu++17", "-I", os.path.join(HERE, "..", "main"),
                    os.path.join(HERE, "render.cpp"), "-o", binary], check=True)
    return binary


def render(binary, mode, body=b"", message="", flavor="matter"):
    result = subprocess.run([binary, mode, message, flavor], input=body, capture_output=True)
    return result.returncode, result.stdout


def handler(binary, start_mode, flavor):
    state = {"mode": start_mode, "saved": b""}
    show = lambda mode, body, message="": render(binary, mode, body, message, flavor)

    class Handler(BaseHTTPRequestHandler):
        def reply(self, data, kind="text/html; charset=utf-8", status=200):
            self.send_response(status)
            self.send_header("Content-Type", kind)
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(data)

        def do_GET(self):
            if self.path.split("?")[0] != "/":
                return self.reply(b"Not found", "text/plain", 404)
            self.reply(show(state["mode"], state["saved"])[1])

        def do_POST(self):
            body = self.rfile.read(int(self.headers.get("Content-Length", 0)))
            if self.path == "/scan":
                return self.reply(json.dumps({"scanning": False, "devices": DEVICES}).encode(), "application/json")
            if self.path == "/save":
                history = state["saved"] + body + b"\n"
                code, page = show(state["mode"], history)
                if code:
                    return self.reply(page, status=400)
                state["saved"] = history  # kept in memory only
                return self.reply(show(state["mode"], history, "Saved (preview).")[1])
            if self.path == "/mqtt-test":
                return self.reply(b"OK (preview): nothing was tested, the device does this on the board.", "text/plain")
            if self.path == "/pair":
                return self.reply(show("normal", state["saved"])[1])
            if self.path == "/setup-mode":
                state["mode"] = "setup"
                return self.reply(show("setup", state["saved"], "Preview is now in setup mode.")[1])
            self.reply(b"Not found", "text/plain", 404)

    return Handler


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mode", choices=["setup", "normal"], default="setup")
    parser.add_argument("--flavor", choices=["matter", "mqtt", "zigbee"], default="matter", help="which firmware's page")
    parser.add_argument("--port", type=int, default=8080)
    parser.add_argument("--host", default="127.0.0.1", help="0.0.0.0 to open it from a phone on your network")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as directory:
        server = ThreadingHTTPServer((args.host, args.port), handler(build(directory), args.mode, args.flavor))
        print(f"Preview ({args.flavor} firmware, {args.mode} mode): http://localhost:{args.port}  Ctrl+C to stop", flush=True)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass


if __name__ == "__main__":
    main()
