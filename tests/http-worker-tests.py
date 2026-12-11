"""Private HTTP worker and native Z# loopback integration."""

from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from subprocess import PIPE, Popen, run
import json
import os
import shutil
import ssl
import sys
import tempfile
import time


ROOT = Path(__file__).resolve().parents[1]
HELPER = ROOT / "native" / "python" / "zsharp_bridge.py"
LIMIT = 1024 * 1024
BINARY = bytes(range(256)) * (LIMIT // 256)
received = []


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *_):
        pass

    def send(self, status, body=b"", **headers):
        self.send_response(status)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Connection", "close")
        for key, val in headers.items():
            self.send_header(key, val)
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if self.path == "/same":
            self.send(302, Location="/auth")
        elif self.path == "/cross":
            self.send(302, Location=self.server.destination + "/auth")
        elif self.path == "/auth":
            received.append(self.headers.get("Authorization"))
            self.send(200, b"authorized")
        elif self.path == "/trickle":
            self.send_response(200)
            self.send_header("Content-Length", "15")
            self.end_headers()
            try:
                for _ in range(15):
                    self.wfile.write(b"x")
                    time.sleep(0.06)
            except OSError:
                pass
        elif self.path == "/large":
            self.send(200, b"x" * (LIMIT + 1))
        elif self.path == "/escaped":
            self.send(200, b"\x01" * LIMIT)
        else:
            self.send(418, b"status")

    def do_POST(self):
        body = self.rfile.read(int(self.headers["Content-Length"]))
        # Echo a full-megabyte binary request including NUL bytes, and send
        # back bytes that reveal any accidental text conversion.
        self.send(200, body, **{"X-Response": "echo"})


class Server(ThreadingHTTPServer):
    def handle_error(self, _request, _address):
        if not isinstance(sys.exc_info()[1], (BrokenPipeError, ConnectionError)):
            super().handle_error(_request, _address)


class Worker:
    def __init__(self, process):
        self.process = process

    def call(self, operation, arguments=()):
        frame = b"\0".join((b"fixture", operation.encode(), json.dumps(arguments).encode()))
        stdin, stdout = self.process.stdin, self.process.stdout
        stdin.write(f"NET {len(frame):08x}\n".encode() + frame)
        stdin.flush()
        header = stdout.read(13)
        assert len(header) == 13, (operation, header)
        reply = stdout.read(int(header[4:12], 16))
        assert header.startswith(b"OK  "), reply
        return json.loads(reply)

    def request(self, name, url, **fields):
        options = {"name": name, "url": url, "onError": f"{name}Error", "onResponse": f"{name}OK", **fields}
        return self.call("HTTP.request", [item for pair in options.items() for item in pair])

    def drain(self):
        events = {}
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            poll = self.call("poll")
            for event in poll["events"]:
                assert event["target"] not in events
                events[event["target"]] = event["args"]
            if not poll["active"]:
                return events
            time.sleep(0.01)
        raise AssertionError("network poll timed out")


def worker_test(worker, url):
    credentials = {"Authorization": "Bearer fixture-only"}
    worker.request("Default", url + "/same", headers=credentials)
    worker.request("Allowed", url + "/same", headers=credentials, redirect="same-origin")
    worker.request("Blocked", url + "/cross", headers=credentials, redirect="same-origin")
    worker.request("Status", url + "/status")
    worker.request("Timeout", url + "/trickle", timeout=200)
    worker.request("Oversize", url + "/large")
    # Mixed worst-case escaping, full binary payloads, and small events in
    # the same queue exercise byte-budgeted polling even when they all finish
    # before the owner returns to its event loop.
    worker.request("Escaped", url + "/escaped")
    worker.request("Binary", url + "/binary", method="POST", bodyHex=BINARY.hex(), responseEncoding="hex")
    worker.request("BinaryText", url + "/binary", method="POST", bodyHex="00ff")
    worker.request("InvalidHex", url + "/binary", method="POST", bodyHex="g0")
    worker.request("Cancel", url + "/trickle")
    worker.call("HTTP.requestCancel", ["Cancel"])
    time.sleep(0.3)
    events = worker.drain()
    assert events["DefaultError"] == ["HTTP redirect refused"], events.keys()
    assert events["AllowedOK"] == [200, "authorized"], events.keys()
    assert events["BlockedError"] == ["Cross-origin HTTP redirect refused"], events.keys()
    assert received == ["Bearer fixture-only"], received
    assert events["StatusOK"] == [418, "status"]
    assert events["TimeoutError"] == ["Request timed out"]
    assert events["CancelError"] == ["Request cancelled"]
    assert events["OversizeError"] == ["HTTP response exceeds 1 MiB"]
    assert events["EscapedOK"] == [200, "\x01" * LIMIT]
    assert events["BinaryOK"] == [200, BINARY.hex()]
    assert events["BinaryTextError"][0].startswith("HTTP body contains NUL bytes")
    assert events["InvalidHexError"][0].startswith("HTTP bodyHex requires hexadecimal pairs")
    assert json.loads(worker.call("HTTP.responseHeaders", ["Binary"]))["X-Response"] == "echo"
    worker.call("shutdown")


def tls_test(stack, pool):
    openssl = shutil.which("openssl")
    if not openssl:
        return
    root = Path(stack.enter_context(tempfile.TemporaryDirectory()))
    cert = root / "localhost.crt"
    key = root / "localhost.key"
    run([openssl, "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1",
         "-nodes", "-days", "1", "-subj", "/CN=localhost", "-addext", "subjectAltName=DNS:localhost",
         "-keyout", str(key), "-out", str(cert)], check=True, capture_output=True, timeout=10)
    server = stack.enter_context(Server(("127.0.0.1", 0), Handler))
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(cert, key)
    server.socket = context.wrap_socket(server.socket, server_side=True)
    pool.submit(server.serve_forever)
    stack.callback(server.shutdown)

    def verify(env, expected):
        with Popen([sys.executable, "-B", "-u", str(HELPER), "--worker"], env=env,
                   stdin=PIPE, stdout=PIPE) as process:
            try:
                worker = Worker(process)
                worker.request("Local", f"https://localhost:{server.server_port}/status")
                worker.request("IP", f"https://127.0.0.1:{server.server_port}/status")
                assert worker.drain() == expected
                worker.call("shutdown")
            finally:
                process.kill()

    untrusted = ["TLS certificate verification failed"]
    verify(os.environ, {"LocalError": untrusted, "IPError": untrusted})
    verify({**os.environ, "SSL_CERT_FILE": str(cert)}, {"LocalOK": [418, "status"], "IPError": untrusted})
    print("HTTPS trust and hostname verification fixture passed")


def native_test(executable, url):
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        (root / "project.zsettings").write_text('''zsharp = type.settings
Project: "HTTP test":
PID: "http_test":
Version: [1.0.0.0]:
Authors: ["Test"]:
Description: "Loopback HTTP test":
ZSharp: [1.3.0.0]:
Dependencies ():
''', encoding="utf-8")
        source = root / "Main.zsharp"
        source.write_text(f'''zsharp = type.script
noticed room Main[] (
    import ZSharp.HTTP():
    noticed brain Start[] (
        HTTP.request(
            url: "{url}/binary":
            method: "POST":
            bodyHex: "00a1fa00":
            responseEncoding: "hex":
            headers[JSON] ({{"Authorization":"Bearer fixture-only"}})
            onResponse: [Main:Main:Echo]:
            onError: [Main:Main:Error]:
        ):
        HTTP.request(
            url: "{url}/escaped":
            onResponse: [Main:Main:Large]:
            onError: [Main:Main:Error]:
        ):
        HTTP.request(
            url: "{url}/cross":
            redirect: "same-origin":
            onResponse: [Main:Main:Echo]:
            onError: [Main:Main:Error]:
        ):
    )
    noticed brain Echo[number Status, text Body] (Print("Echo " + Status + " " + Body):)
    noticed brain Large[number Status, text Body] (Print("Large " + Status + " " + Body):)
    noticed brain Error[text Message] (Print("Error " + Message):)
)
''', encoding="utf-8")
        environment = {**os.environ, "ZSHARP_PYTHON_RUNTIME": sys.executable,
                       "ZSHARP_PYTHON_BRIDGE": str(HELPER), "PYTHONDONTWRITEBYTECODE": "1"}
        result = run([executable, "run", str(source)], cwd=root, env=environment,
                     capture_output=True, text=True, timeout=15)
        assert result.returncode == 0, result.stderr + result.stdout
        assert "Echo 200 00a1fa00" in result.stdout, result.stderr + result.stdout
        assert "Large 200 " + "\x01" * LIMIT + "\n" in result.stdout, result.stderr + result.stdout[:300]
        assert "Error Cross-origin HTTP redirect refused" in result.stdout, result.stderr + result.stdout
        assert not list(root.glob(".zsharp-python-*"))


def main():
    with ExitStack() as stack:
        first = stack.enter_context(Server(("127.0.0.1", 0), Handler))
        second = stack.enter_context(Server(("127.0.0.1", 0), Handler))
        first.destination = f"http://127.0.0.1:{second.server_port}"
        url = f"http://127.0.0.1:{first.server_port}"
        pool = stack.enter_context(ThreadPoolExecutor())
        for server in (first, second):
            pool.submit(server.serve_forever)
            stack.callback(server.shutdown)
        process = stack.enter_context(Popen([sys.executable, "-B", "-u", str(HELPER), "--worker"],
                                           stdin=PIPE, stdout=PIPE))
        stack.callback(process.kill)
        worker_test(Worker(process), url)
        print("HTTP framed worker fixture passed")
        tls_test(stack, pool)
        if len(sys.argv) == 2:
            native_test(sys.argv[1], url)
            print("Native Z# HTTP fixture passed")


if __name__ == "__main__":
    main()
