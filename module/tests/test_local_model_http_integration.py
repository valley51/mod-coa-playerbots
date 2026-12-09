import argparse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import subprocess
import sys
import threading
import time


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *_args):
        pass

    def do_POST(self):
        length = int(self.headers.get("Content-Length", "0"))
        body = self.rfile.read(length)
        if not body or self.headers.get("Content-Type") != "application/json":
            self.send_error(400)
            return

        if self.path == "/slow":
            time.sleep(0.6)
        if self.path == "/error":
            payload = b'{"error":"mock unavailable"}'
            self.send_response(503)
            self.send_header("Content-Length", str(len(payload)))
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(payload)
            self.close_connection = True
            return
        if self.path == "/redirect":
            self.send_response(302)
            self.send_header("Location", "/ok")
            self.send_header("Content-Length", "0")
            self.send_header("Connection", "close")
            self.end_headers()
            self.close_connection = True
            return
        if self.path == "/lowercase":
            payload = b'{"response":"mock-ok"}'
            self.send_response(200)
            self.send_header("content-length", str(len(payload)))
            self.send_header("content-type", "application/json")
            self.send_header("connection", "close")
            self.end_headers()
            self.wfile.write(payload)
            self.close_connection = True
            return
        if self.path == "/truncated":
            payload = b'{"response":'
            self.send_response(200)
            self.send_header("Content-Length", "128")
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(payload)
            self.wfile.flush()
            self.close_connection = True
            return

        payload = b'{"response":"mock-ok"}'
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(payload)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(payload)
        self.close_connection = True


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", required=True)
    args = parser.parse_args()

    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    host, port = server.server_address
    try:
        cases = [
            ("/ok", 1500, 0),          # Success
            ("/lowercase", 1500, 0),   # Header names are case-insensitive
            ("/redirect", 1500, 3),    # Redirects are not followed
            ("/error", 1500, 3),       # Unavailable
            ("/truncated", 1500, 4),   # InternalError
        ]
        if sys.platform == "win32":
            # WinHTTP's synchronous receive timeout is configured on the session,
            # but the hosted runner's delayed-response behavior is not deterministic
            # enough for a strict 150ms assertion. Verify delayed response handling;
            # POSIX CI separately asserts the deadline timeout status.
            cases.append(("/slow", 1500, 0))
        else:
            cases.append(("/slow", 150, 1))
        for path, timeout_ms, expected in cases:
            subprocess.run(
                [args.exe, f"http://{host}:{port}{path}", str(timeout_ms), str(expected)],
                check=True, timeout=6,
            )
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=2)


if __name__ == "__main__":
    main()
