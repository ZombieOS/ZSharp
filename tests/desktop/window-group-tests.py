"""Check simultaneous desktop window projects without a display or a real user profile."""

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile


binary = Path(sys.argv[1]).resolve()
example = Path(__file__).resolve().parents[2] / "examples" / "desktop-panels"
with tempfile.TemporaryDirectory(prefix="zsharp-panels-") as folder:
    project = Path(folder) / "Panel Studio"
    shutil.copytree(example, project, ignore=shutil.ignore_patterns("Packages", ".ztemp"))
    env = dict(os.environ, HOME=folder, LOCALAPPDATA=folder, XDG_DATA_HOME=folder,
               ZSHARP_PACKAGE_CACHE=str(Path(folder) / "cache"), ZSHARP_SKIP_UPDATE_CHECK="1",
               ZSHARP_SKIP_ASSOCIATION_INSTALL="1", ZSHARP_SKIP_DESKTOP_INTEGRATION="1",
               ZSHARP_HUB_CONSOLE_ONLY="1")

    def run(*args, error=None):
        result = subprocess.run([binary, *args], cwd=project, env=env, capture_output=True,
                                text=True, encoding="utf-8", timeout=15)
        output = result.stdout + result.stderr
        if error is None:
            assert result.returncode == 0, (args, output)
        else:
            assert result.returncode != 0 and error in output, (args, error, output)

    settings = project / "project.zsettings"
    toolbar = project / "Toolbar.zsharp"
    controls = project / "Controls.zsharp"
    for item in [settings, *project.glob("*.zsharp")]:
        run("check", item)

    run("package", "app", project, "PanelStudio", "--unbytecode")
    package = project / "Packages" / "PanelStudio.zapp"
    data = package.read_bytes()
    assert b".zsharp-bytecode/startup.zbc" in data
    for module in ["Controls", "Taskbar", "Toolbar"]:
        assert f".zsharp-bytecode/modules/{module}.zsharp.zbc".encode() in data
    with zipfile.ZipFile(package.with_name("PanelStudio-unbytecoded.zapp")) as archive:
        for item in [settings, *project.glob("*.zsharp"), *project.glob("*.zss")]:
            assert archive.read(item.name) == item.read_bytes()

    def variants(path, original, cases):
        source = path.read_text(encoding="utf-8")
        assert original in source
        for replacement, error in cases:
            path.write_text(source.replace(original, replacement), encoding="utf-8")
            run("check", path, error=error)
        path.write_text(source, encoding="utf-8")

    variants(toolbar, "monitor: 1:", [
        ("monitor: 999:", None), ("monitor: 0:", "monitor must"),
        ("monitor: -1:", "monitor must"), ("monitor: 1.5:", "monitor"),
        ("monitor: 1px:", "monitor number"),
    ])
    variants(toolbar, "edge: top:\n        reserveWorkArea: dead:", [
        *((f"edge: {side}: reserveWorkArea: alive:", None)
          for side in ("top", "right", "bottom", "left")),
        ("edge: corner:", "edge must"), ("edge: none:", None),
        ("reserveWorkArea: alive:", "reserveWorkArea requires"),
        ("edge: none: reserveWorkArea: alive:", "reserveWorkArea requires"),
    ])
    variants(toolbar, "showInTaskbar: dead: showInAltTab: dead:", [
        (f"showInTaskbar: {taskbar}: showInAltTab: {switcher}:", None)
        for taskbar in ("alive", "dead") for switcher in ("alive", "dead")
    ])
    variants(settings, '"Toolbar.zsharp"', [
        ('"Settings.zsharp"', "duplicate window file name"),
        ('"panels/Taskbar.zsharp"', "duplicate window file name"),
        ('"settings.zsharp"', "duplicate window file name"),
        ('"Controls.zsharp"', "must use zsharp = type.script:window"),
        ('"../Toolbar.zsharp"', "segments"),
        ('"Toolbar.zss"', "must identify a .zsharp file"),
        ('"Missing.zsharp"', "Window AlsoOpen"),
    ])
    variants(settings, "2.0.0.0", [("1.5.0.0", "Window AlsoOpen requires")])
    variants(settings, 'Startup: "Settings.zsharp":', [("", "Window must define Startup")])
    variants(controls, "import ZSharp.Window():", [("", "requires import ZSharp.Window()")])
    variants(controls, "Window.hide():", [
        ('Window.hide("Settings", "Toolbar"):', "too many arguments"),
        ('Window.show("Toolbar"): Window.hide("Settings"):', None),
        *[(f'number Metric = Window.{op}("Toolbar"):', None) for op in (
            "monitorCount", "monitor", "monitorWidth", "monitorHeight", "monitorX", "monitorY",
            "workWidth", "workHeight", "workX", "workY", "dpi")],
        *[(f'Window.{op}("Settings"):', None) for op in (
            "maximize", "minimize", "toggleMaximize", "restore", "close")],
    ])
    (project / ".zignore").write_text("Toolbar.zsharp\n", encoding="utf-8")
    run("package", "app", project, "Ignored", error="Toolbar.zsharp")
    print("PASS: window group settings, controls, monitor queries, validation and both package formats")
