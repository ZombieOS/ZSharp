"""Exercise the Gen 2 Z# web APIs through the native executable on loopback."""

import concurrent.futures
import http.client
import json
import os
from pathlib import Path
import queue
import shutil
import subprocess
import sys
import tempfile
import threading
import zipfile


ROOT = Path(__file__).resolve().parents[2]


def command(executable, root, *args):
    environment = {**os.environ, "NATIVE_WEB_OS_TEST": "process-value"}
    result = subprocess.run([executable, *args], cwd=root, env=environment,
                            capture_output=True, text=True, timeout=30)
    assert result.returncode == 0, (result.returncode, args, result.stdout, result.stderr)
    return result


def request(port, method, path, body=None, headers=None, chunked=False):
    connection = http.client.HTTPConnection("127.0.0.1", port, timeout=8)
    try:
        connection.request(method, path, body, headers or {}, encode_chunked=chunked)
        reply = connection.getresponse()
        return reply.status, {k.lower(): v for k, v in reply.getheaders()}, reply.read()
    finally:
        connection.close()


def language(executable, root):
    shutil.copyfile(ROOT / "tests/fixtures/syntax/NativeErrors.zsharp", root / "NativeErrors.zsharp")
    shutil.copyfile(ROOT / "examples/native-web/project.zsettings", root / "project.zsettings")
    (root / "fixture.env").write_text(
        '# first line\n\nDemo = "local=a#b" # inline\nBlank=\nNATIVE_WEB_OS_TEST=dotenv-value\n',
        encoding="utf-8",
    )
    (root / "bad.env").write_text('Nothing="unterminated\n', encoding="utf-8")
    command(executable, root, "check", str(root / "NativeErrors.zsharp"))
    source = command(executable, root, "run", str(root / "NativeErrors.zsharp"))
    assert source.stdout.splitlines() == [
        "file=local=a#b", "present alive missing dead", "system=process-value",
        "cannot divide by zero", "after error", "nested cleanup", "nested",
        "before loop end", "before return", "answer 42", "-3", "1.2857",
        "invalid dotenv assignment on line 1",
    ], source.stdout
    events = [json.loads(line) for line in source.stderr.splitlines() if line.startswith("{")]
    assert len(events) == 1 and events[0]["message"] == "secret: [REDACTED]", source.stderr
    assert events[0]["level"] == "warn" and events[0]["requestId"] == "test-request"
    assert events[0]["timestamp"].endswith("Z")
    command(executable, root, "compile", str(root / "NativeErrors.zsharp"), "-o", str(root / "NativeErrors.zbc"))
    compiled = command(executable, root, "run-bytecode", str(root / "NativeErrors.zbc"))
    assert compiled.stdout == source.stdout
    (root / ".env.production").write_text("SECRET=private\n", encoding="utf-8")
    (root / "secrets.env").mkdir()
    (root / "secrets.env" / "key.txt").write_text("private", encoding="utf-8")
    command(executable, root, "package", "pack", str(root), "NativeWebTest")
    with zipfile.ZipFile(root / "Packages/NativeWebTest.zpackage") as archive:
        assert not any(".env" in name.lower() for name in archive.namelist())


def server(executable, root):
    source = ROOT / "examples/native-web"
    shutil.copytree(source, root, dirs_exist_ok=True)
    public = root / "public"
    (public / "1.env").write_text("PRIVATE=example\n", encoding="utf-8")
    (public / "Backend.zsharp").write_text(
        'zsharp = type.script\n// import ZSharp.Browser():\nnoticed room Main[] ()\n',
        encoding="utf-8",
    )
    (public / "Frontend.zsharp").write_text(
        'zsharp = type.script\nnoticed room Main[] ( import ZSharp.Browser(): )\n',
        encoding="utf-8",
    )
    (public / "Mixed.zsharp").write_text(
        'zsharp = type.script\nnoticed room Main[] ( import ZSharp.Browser(): import ZSharp.ENV(): )\n',
        encoding="utf-8",
    )
    (root / "secret.txt").write_text("outside-public-root", encoding="utf-8")
    try:
        (public / "escape.txt").symlink_to(root / "secret.txt")
    except OSError:
        pass
    with subprocess.Popen([executable, "run", str(root / "Main.zsharp")], cwd=root,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True) as process:
        lines = queue.Queue()
        errors = []
        stderr_reader = threading.Thread(target=lambda: errors.extend(process.stderr), daemon=True)
        stderr_reader.start()
        threading.Thread(target=lambda: lines.put(process.stdout.readline()), daemon=True).start()
        try:
            line = lines.get(timeout=15)
            assert line.startswith("Listening "), (line, process.poll())
            port = int(line.split()[1])
            status, headers, data = request(port, "GET", "/hello/alex?message=hi%20there")
            assert (status, data) == (200, b"alex hi there")
            assert "x-request-id" in headers and headers["x-zsharp-demo"] == "alive"
            assert request(port, "HEAD", "/hello/alex")[2] == b""
            raw = b"\x00\xff\r\ndata \x00"
            status, headers, data = request(port, "POST", "/echo", raw, {"X-Test": "header"})
            assert (status, headers["x-echo"], data) == (200, "header", raw)
            assert request(port, "POST", "/echo", iter((raw[:2], raw[2:])), chunked=True)[0::2] == (200, raw)
            assert request(port, "POST", "/echo", b"x" * 1025)[0] == 413
            assert request(port, "GET", "/failure")[0::2] == (500, b"Internal server error")
            assert request(port, "GET", "/round")[0::2] == (200, b"minor units 12")
            assert b"native web example" in request(port, "GET", "/")[2]
            assert request(port, "GET", "/Frontend.zsharp")[0] == 200
            for secret in ("/1.env", "/Backend.zsharp", "/Mixed.zsharp", "/escape.txt"):
                assert request(port, "GET", secret)[0] == 404, secret

            _, headers, csrf = request(port, "POST", "/login", b"")
            cookie = headers["set-cookie"].split(";")[0]
            assert "HttpOnly" in headers["set-cookie"] and "SameSite=Strict" in headers["set-cookie"]
            old_headers = {"Cookie": cookie, "X-CSRF": csrf.decode("ascii")}
            assert request(port, "POST", "/rotate", b"", {"Cookie": cookie})[0] == 403
            status, next_headers, next_csrf = request(port, "POST", "/rotate", b"", old_headers)
            assert status == 200 and next_csrf != csrf
            assert request(port, "POST", "/rotate", b"", old_headers)[0] == 403
            cookie = next_headers["set-cookie"].split(";")[0]
            authenticated = {"Cookie": cookie, "X-CSRF": next_csrf.decode("ascii")}
            assert request(port, "POST", "/logout", b"", authenticated)[0] == 204
            assert request(port, "POST", "/rotate", b"", authenticated)[0] == 403
            with concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool:
                replies = list(pool.map(lambda i: request(port, "GET", f"/hello/{i}")[2], range(16)))
            assert replies == [f"{i} ".encode() for i in range(16)]
            assert request(port, "POST", "/shutdown", b"")[0] == 204
            assert process.wait(timeout=10) == 0
            stderr_reader.join(timeout=5)
            assert not stderr_reader.is_alive()
            error = "".join(errors)
            assert "HTTP handler failed" in error and "private request exception" not in error
        finally:
            if process.poll() is None:
                process.terminate()
                process.wait(timeout=10)


if __name__ == "__main__":
    binary = str(Path(sys.argv[1]).resolve())
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        language(binary, root)
    with tempfile.TemporaryDirectory() as directory:
        server(binary, Path(directory))
    print("Native web, exception, environment, logging and rounding checks passed")
