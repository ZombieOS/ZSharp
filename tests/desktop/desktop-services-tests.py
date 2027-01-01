"""Exercise the native desktop services in a console VM without opening any windows."""
import argparse
from decimal import Decimal
import http.client
import os
from pathlib import Path
import queue
import subprocess
import sys
import tempfile
import threading
import time


SETTINGS = """zsharp = type.settings
Project: "Desktop services":
PID: "desktop_services":
Version: [1.0.0.0]:
Authors: ["Z# Tests"]:
Description: "Native desktop services test":
ZSharp: [2.0.0.0]:
Dependencies ():
"""
FIELDS = ("cpuPercent", "memoryUsedBytes", "memoryTotalBytes", "gpuPercent",
          "receiveBytesPerSecond", "sendBytesPerSecond", "keyboardLayout")


def script(body, *modules):
    imports = "\n".join(f" import ZSharp.{module}():" for module in modules)
    return f"""zsharp = type.script
noticed room Main[] (
{imports}
 noticed brain Start[] (
  {body}
 )
)
"""


def probe():
    rows = "\n".join(
        f'  Print("{name}=" + Hardware.available("{name}") + "," + Hardware.{name}()):'
        for name in FIELDS
    )
    return script(f"""
  Print("coldCPU=" + Hardware.cpuPercent()):
  Print("coldGPU=" + Hardware.gpuPercent()):
  Print("coldNet=" + Hardware.receiveBytesPerSecond()):
  Print("unknown=" + Hardware.available("notACounter")):
  number Delay = 300:
  number Before = Timer.monotonicMs():
  Timer.afterMs(0):
  number Middle = Timer.monotonicMs():
  Timer.afterMs(Delay + 0.5):
  number After = Timer.monotonicMs():
  Print("before=" + Before):
  Print("middle=" + Middle):
  Print("after=" + After):
{rows}
""", "Timer", "Hardware")


def check_samples(output):
    rows = dict(line.split("=", 1) for line in output.splitlines())
    for key in ("coldCPU", "coldGPU", "coldNet"):
        assert rows[key] == "-1", rows
    assert rows["unknown"] == "dead", rows
    clocks = [Decimal(rows[key]) for key in ("before", "middle", "after")]
    assert 0 <= clocks[0] <= clocks[1] <= clocks[2], clocks
    assert any(value % 1 for value in clocks), clocks
    assert clocks[2] - clocks[1] >= Decimal("300.5"), clocks
    for name in FIELDS:
        status, value = rows[name].split(",", 1)
        if name == "keyboardLayout":
            assert (status, value) == ("dead", "") or (
                status == "alive" and value.isascii() and value.isalpha() and value.isupper()
            ), rows
        else:
            assert (status, value) == ("dead", "-1") or (
                status == "alive" and value.isdecimal()
            ), rows
            if name.endswith("Percent"):
                assert int(value) <= 100, rows
    assert rows["cpuPercent"].startswith("alive,"), rows
    used, total = (int(rows[key].split(",")[1]) for key in ("memoryUsedBytes", "memoryTotalBytes"))
    assert 0 <= used <= total and total > 0, rows
    if sys.platform != "win32":
        assert rows["gpuPercent"] == "dead,-1" and rows["keyboardLayout"] == "dead,", rows


def check_web(exe, project, env):
    """The rate baseline must outlive each HTTP handler's private heap."""
    (project / "public").mkdir()
    (project / "Main.zsharp").write_text("""zsharp = type.script
noticed room Main[] (
 import ZSharp.Hardware():
 import ZSharp.Server():
 noticed brain Start[] (
  Server.route("GET", "/load", [Main:Main:Load]):
  Server.route("POST", "/stop", [Main:Main:StopServer]):
  Server.listen("127.0.0.1", 0, "public", 8, 1024, 3000):
  Print("Listening " + Server.port()):
 )
 noticed brain Load[] (
  Server.respond(200, "" + Hardware.cpuPercent()):
 )
 noticed brain StopServer[] (
  Server.respond(204, ""):
  Server.stop():
 )
)
""", encoding="utf-8")
    with subprocess.Popen([exe, "run", "Main.zsharp"], cwd=project, env=env,
                          stdout=subprocess.PIPE, text=True) as process:
        lines = queue.Queue()
        threading.Thread(target=lambda: lines.put(process.stdout.readline()), daemon=True).start()
        try:
            line = lines.get(timeout=15)
            assert line.startswith("Listening "), (line, process.poll())
            port = int(line.split()[1])

            def request(method, path, status):
                client = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
                try:
                    client.request(method, path)
                    response = client.getresponse()
                    data = response.read()
                    assert response.status == status, (response.status, data)
                    return data
                finally:
                    client.close()

            cold = int(request("GET", "/load", 200))
            time.sleep(0.35)
            warm = int(request("GET", "/load", 200))
            request("POST", "/stop", 204)
            assert process.wait(timeout=10) == 0
            assert cold == -1 and 0 <= warm <= 100, (cold, warm)
        finally:
            if process.poll() is None:
                process.kill()
    print("PASS: hardware rate baseline survives HTTP request cleanup")


def main(exe, folder, web):
    project = folder / "Project"
    project.mkdir()
    env = dict(os.environ, HOME=str(folder), LOCALAPPDATA=str(folder), XDG_DATA_HOME=str(folder),
               ZSHARP_PACKAGE_CACHE=str(folder / "cache"), ZSHARP_SKIP_UPDATE_CHECK="1",
               ZSHARP_SKIP_ASSOCIATION_INSTALL="1", ZSHARP_SKIP_DESKTOP_INTEGRATION="1",
               ZSHARP_HUB_CONSOLE_ONLY="1", ZSHARP_DESKTOP_DISABLE_ACTIONS="1")
    settings = project / "project.zsettings"
    settings.write_text(SETTINGS, encoding="utf-8")
    source = project / "Main.zsharp"

    def run(*args, error=None):
        result = subprocess.run([exe, *args], cwd=project, env=env, text=True, capture_output=True,
                                encoding="utf-8", timeout=15)
        output = result.stdout + result.stderr
        if error is None:
            assert result.returncode == 0, (args, output)
        else:
            assert result.returncode != 0 and error.lower() in output.lower(), (args, error, output)
        return result.stdout

    def check(text, error=None):
        source.write_text(text, encoding="utf-8")
        run("check", source, error=error)

    for module, op in (("Timer", "Timer.afterMs(1):"),
                       ("Hardware", "Print(Hardware.cpuPercent()):"),
                       ("Desktop", "Desktop.openTray():"),
                       ("Window", "Print(Window.isFullscreenCovered()):")):
        check(script(op), f"requires import ZSharp.{module}()")
        valid = script(op, module)
        check(valid)
        check(valid + "noticed room Web[] ( import ZSharp.Browser(): )\n", "browser")
        settings.write_text(SETTINGS.replace("2.0.0.0", "1.5.0.0"), encoding="utf-8")
        check(valid, "requires ZSharp: [2.0.0.0]")
        settings.write_text(SETTINGS, encoding="utf-8")

    check(script("Timer.afterMs(604800000):", "Timer"))  # Compile the upper bound only.
    for body, error in (
        ("Timer.afterMs():", "too few"),
        ("Timer.scheduleMs(1):", "too few"),
        ("Timer.cancel(0):", "too many"),
        ("Print(Timer.monotonicMs(0)):", "too many"),
        ("Print(Timer.afterMs(0)):", "statement"),
        ("Print(Hardware.available()):", "too few"),
        ("Print(Hardware.memoryUsedBytes(1)):", "too many"),
        ("Desktop.openWifi(1):", "too many"),
    ):
        check(script(body, "Timer", "Hardware", "Desktop"), error)

    check(probe())
    check_samples(run("run", source))
    run("compile", source, "-o", "Main.zbc")
    check_samples(run("run-bytecode", "Main.zbc"))

    duration_error = "expects a number from 0 to 604800000"
    for body, error in (
        ("Timer.afterMs(0 - 0.5):", duration_error),
        ("Timer.afterMs(604800000.5):", duration_error),
        ('Timer.afterMs("5"):', duration_error),
        ("Timer.afterMs(alive):", duration_error),
        ('Timer.scheduleMs(1, "Main:Main:Tick"):', "requires a running native desktop window"),
        ("Timer.cancel():", "requires a running native desktop window"),
        ("Print(Hardware.available(1)):", "expects a counter name as text"),
    ):
        check(script(body, "Timer", "Hardware"))
        run("run", source, error=error)
    for panel in ("openWifi", "openBluetooth", "openTray", "openKeyboardLayout"):
        check(script(f"Desktop.{panel}():", "Desktop"))
        run("run", source, error="desktop actions are disabled")
    print("PASS: desktop services, timers, hardware, disabled panels and native Gen 2 guards")
    if web:
        check_web(exe, project, env)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("--web", action="store_true")
    options = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="zsharp-services-") as temp:
        main(options.executable.resolve(), Path(temp), options.web)
