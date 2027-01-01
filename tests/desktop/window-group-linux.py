"""Run Panel Studio on a disposable X display. No hints reach the user's WM."""

import ctypes
from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile
import time


def wait_for(check, what):
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        result = check()
        if result:
            return result
        time.sleep(0.05)
    raise AssertionError(f"Timed out waiting for {what}")


def query(*args):
    return subprocess.run(args, capture_output=True, text=True, timeout=3).stdout.strip()


def visible(title):
    return query("xdotool", "search", "--onlyvisible", "--name", f"^{title}$")


def click(window, x, y):
    subprocess.run(["xdotool", "mousemove", "--window", window, str(x), str(y),
                    "click", "1"], check=True, timeout=3)


def exercise(binary):
    # Only called inside xvfb-run. Keep the real project and home untouched.
    example = Path(__file__).resolve().parents[2] / "examples" / "desktop-panels"
    project = Path.cwd() / "panels"
    shutil.copytree(example, project, ignore=shutil.ignore_patterns("Packages", ".ztemp"))
    toolbar = project / "Toolbar.zsharp"
    toolbar.write_text(toolbar.read_text().replace("reserveWorkArea: dead:", "reserveWorkArea: alive:"))
    controls = project / "Controls.zsharp"
    controls.write_text(controls.read_text().replace(
        "Count = Count + 1:", 'Count = Count + 1: Settings.Design.title.set: ("Clicks " + Count):'))

    wm = subprocess.Popen(["openbox", "--sm-disable"])
    try:
        wait_for(lambda: "window id" in query("xprop", "-root", "_NET_SUPPORTING_WM_CHECK"), "Openbox")
        app = subprocess.Popen([binary, "run", "Settings.zsharp"], cwd=project)
        try:
            settings = wait_for(lambda: visible("Panel Studio"), "Settings")
            top = wait_for(lambda: visible("Panel Studio - Toolbar"), "Toolbar")
            bottom = wait_for(lambda: visible("Panel Studio - Taskbar"), "Taskbar")
            assert len({settings, top, bottom}) == 3
            for panel in (top, bottom):
                hints = query("xprop", "-id", panel, "_NET_WM_STATE")
                for flag in ("ABOVE", "SKIP_TASKBAR", "SKIP_PAGER"):
                    assert f"_NET_WM_STATE_{flag}" in hints, hints

            def reserved(y):
                return f"= 0, {y}, 1280, {800 - y}" in query("xprop", "-root", "_NET_WORKAREA")

            wait_for(lambda: reserved(44), "top edge reservation")
            for count, (window, x, y) in enumerate(
                    [(settings, 110, 205), (top, 1216, 22), (bottom, 300, 28)], 1):
                click(window, x, y)
                wait_for(lambda: visible(f"Clicks {count}") == settings, "shared counter")
                assert query("xdotool", "getactivewindow") == settings
            click(settings, 250, 205)
            wait_for(lambda: reserved(0), "release on hide")
            click(settings, 250, 205)
            wait_for(lambda: reserved(44), "reservation on show")
            click(settings, 390, 205)
            wait_for(lambda: not visible("Clicks 3"), "hidden Settings")
            click(bottom, 65, 28)
            wait_for(lambda: visible("Clicks 3"), "restored Settings")
            click(bottom, 414, 28)
            assert app.wait(timeout=5) == 0
            wait_for(lambda: reserved(0), "release on quit")
        finally:
            if app.poll() is None:
                app.kill()
                app.wait()
        timers = Path.cwd() / "timers"
        shutil.copytree(Path(__file__).resolve().parents[1] / "fixtures" / "timer_project", timers,
                        ignore=shutil.ignore_patterns("Packages", ".ztemp"))
        app = subprocess.Popen([binary, "run", "Main.zsharp"], cwd=timers)
        try:
            window = wait_for(lambda: visible("Timer passed"), "timer callbacks and cancellation")
            subprocess.run(["xdotool", "windowactivate", "--sync", window,
                            "key", "alt+F4"], check=True, timeout=3)
            assert app.wait(timeout=3) == 0
        finally:
            if app.poll() is None:
                app.kill()
                app.wait()
    finally:
        wm.terminate()
        wm.wait(timeout=5)
    print("PASS: GTK window group, shared state, focus, struts, visibility and quit")


if __name__ == "__main__":
    for tool in ("Xvfb", "xvfb-run", "xauth", "openbox", "xdotool", "xprop"):
        if not shutil.which(tool):
            print(f"SKIP: missing {tool}")
            sys.exit(77)
    try:
        ctypes.CDLL("libgtk-3.so.0")
    except OSError:
        print("SKIP: missing GTK 3")
        sys.exit(77)
    with tempfile.TemporaryDirectory(prefix="zsharp-panels-") as home:
        env = {k: v for k, v in os.environ.items() if not k.startswith(("ZSHARP_", "XDG_CONFIG_"))}
        env.update(HOME=home, XDG_CONFIG_HOME=home, XDG_DATA_HOME=home, XDG_CACHE_HOME=home,
                   GDK_BACKEND="x11", GDK_SCALE="1", GSETTINGS_BACKEND="memory", LC_ALL="C.UTF-8",
                   ZSHARP_SKIP_DESKTOP_INTEGRATION="1", ZSHARP_SKIP_ASSOCIATION_INSTALL="1",
                   ZSHARP_SKIP_UPDATE_CHECK="1", ZSHARP_HUB_CONSOLE_ONLY="1")
        subprocess.run(["xvfb-run", "-a", "-s", "-screen 0 1280x800x24 -nolisten tcp",
                        sys.executable, "-I", "-B", "-c",
                        'import runpy,sys; runpy.run_path(sys.argv[1])["exercise"](sys.argv[2])',
                        Path(__file__).resolve(), Path(sys.argv[1]).resolve()],
                       check=True, env=env, cwd=home)
