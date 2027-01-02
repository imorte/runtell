"""The server that ./deploy.sh of the "site" project talks to. Keeps what it gets in memory.

usage: registry.py <port>
"""
import json
import sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

stored = {}


class Registry(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"  # so that curl need not wait a second before an upload

    def do_GET(self):
        body = json.dumps({"release": sorted(stored)[-1] if stored else None}).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_PUT(self):
        stored[self.path] = self.rfile.read(int(self.headers.get("Content-Length", 0)))
        self.send_response(201)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def log_message(self, *args):
        pass


ThreadingHTTPServer(("127.0.0.1", int(sys.argv[1])), Registry).serve_forever()
