"""Check VM ownership and shutdown ordering using both Rust entry point ABIs."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import http.client
import os
from pathlib import Path
import queue
import shutil
import subprocess
import sys
import tempfile
import threading


ROOT = Path(__file__).resolve().parents[2]
SUFFIX = {"win32": ".dll", "darwin": ".dylib"}.get(sys.platform, ".so")
START = """zsharp = type.script
noticed room Main[] (
 import rust:rust_test.Rust.Counter():
 noticed brain Start[] (
  number First = Function.call(rust:Rust.Counter:next):
  number Second = Function.call(rust:Rust.Counter:next):
  Print(First):
  Print(Second):
 )
 noticed brain Shutdown[] (
  number Third = Function.call(rust:Rust.Counter:next):
  Print(Third):
 )
)
"""
SERVER = """zsharp = type.script
noticed room Main[] (
 import rust:rust_test.Rust.Counter():
 import ZSharp.Server():
 noticed brain Start[] (
  Server.route("GET", "/next", [Main:Main:Next]):
  Server.route("POST", "/stop", [Main:Main:StopServer]):
  Server.listen("127.0.0.1", 0, "public", 8, 1024, 3000):
  Print("Listening " + Server.port()):
 )
 noticed brain Next[] (
  number Count = Function.call(rust:Rust.Counter:next):
  Server.respond(200, "" + Count):
 )
 noticed brain StopServer[] (
  Server.stop():
  wait(100ms):
  number Final = Function.call(rust:Rust.Counter:next):
  Server.respond(200, "" + Final):
 )
)
"""


def test_server(executable, root, env, log):
    (root / "Main.zsharp").write_text(SERVER, encoding="utf-8")
    (root / "public").mkdir()
    with subprocess.Popen([executable, "run", "Main.zsharp"], cwd=root, env=env,
                          stdout=subprocess.PIPE, text=True) as process:
        lines = queue.Queue()
        threading.Thread(target=lambda: lines.put(process.stdout.readline()), daemon=True).start()
        try:
            line = lines.get(timeout=15)
            assert line.startswith("Listening "), (line, process.poll())
            port = int(line.split()[1])

            def request(method, path, status):
                client = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
                try:
                    client.request(method, path)
                    response = client.getresponse()
                    data = response.read()
                    assert response.status == status, (response.status, data)
                    return data
                finally:
                    client.close()

            with ThreadPoolExecutor(max_workers=8) as pool:
                values = list(pool.map(lambda _: int(request("GET", "/next", 200)), range(24)))
            assert sorted(values) == list(range(1, 25)), values
            assert not log.exists(), "shutdown ran while the server was active"
            # The last handler still uses Rust after requesting server shutdown.
            assert request("POST", "/stop", 200) == b"25"
            assert process.wait(timeout=10) == 0
            assert log.read_bytes() == b"25\n"
        finally:
            if process.poll() is None:
                process.kill()


def test_abi(executable, root, version, fixture, web):
    log = root / "shutdown.log"
    env = dict(os.environ, LOCALAPPDATA=str(root), HOME=str(root), XDG_DATA_HOME=str(root),
               ZSHARP_SKIP_UPDATE_CHECK="1", ZSHARP_SKIP_ASSOCIATION_INSTALL="1",
               ZSHARP_SKIP_DESKTOP_INTEGRATION="1", ZSHARP_HUB_CONSOLE_ONLY="1",
               ZSHARP_TEST_RUST_LOG=str(log))
    (root / "Rust").mkdir(parents=True)
    library = root / "Rust" / ("Counter.zrust" + SUFFIX)
    if fixture:
        shutil.copyfile(fixture, library)
    else:
        flags = ["-DTEST_RUST_V2=1"] if version == 2 else []
        subprocess.run(["cc", "-std=c11", "-shared", "-fPIC", *flags, "-I", ROOT / "native/include",
                        ROOT / "tests/interop/runtime-rust-modules.c", "-o", library], check=True)
    (root / "Rust/Counter.rs").write_text("// Prebuilt test module.\n", encoding="utf-8")
    project = (ROOT / "tests/fixtures/rust_project/project.zsettings").read_text(encoding="utf-8")
    (root / "project.zsettings").write_text(project.replace("ZSharp: [1.1.4.0]", "ZSharp: [2.0.0.0]"),
                                             encoding="utf-8")
    main = root / "Main.zsharp"
    main.write_text(START, encoding="utf-8")

    def run(*args, failure=False):
        result = subprocess.run([executable, *args], cwd=root, env=env, timeout=20,
                                text=True, capture_output=True)
        assert (result.returncode != 0) == failure, (args, result.stdout, result.stderr)
        return result

    run("compile", "Main.zsharp", "-o", "Main.zbc")
    assert not log.exists()
    for args in [("run", "Main.zsharp"), ("run-bytecode", "Main.zbc")]:
        result = run(*args)
        assert result.stdout.splitlines() == ["1", "2", "3"], (args, result.stdout, result.stderr)
        assert log.read_bytes() == b"3\n"
        log.unlink()
    main.write_text(START.replace("Second = Function.call(rust:Rust.Counter:next)",
                                  "Second = Function.call(rust:Rust.Counter:reject)"), encoding="utf-8")
    result = run("run", "Main.zsharp", failure=True)
    assert "Rust fixture rejected the call" in result.stderr, result.stderr
    assert log.read_bytes() == b"2\n"
    log.unlink()
    if web:
        test_server(executable, root, env, log)
    print(f"Rust ABI v{version} VM lifetime and shutdown passed" + (" including HTTP workers" if web else ""))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("v1", nargs="?", type=Path)
    parser.add_argument("v2", nargs="?", type=Path)
    parser.add_argument("--web", action="store_true")
    options = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="zsharp-rust-") as temp:
        for version, fixture in enumerate((options.v1, options.v2), start=1):
            if version == 2 and options.v1 and not fixture:
                break
            test_abi(options.executable.resolve(), Path(temp) / str(version), version, fixture, options.web)
