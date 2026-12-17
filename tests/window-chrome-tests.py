"""Test Gen 2 desktop window syntax, packaging and errors without a display."""

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile


binary = Path(sys.argv[1]).resolve()
example = Path(__file__).resolve().parents[1] / "examples" / "custom-title-bar"
with tempfile.TemporaryDirectory(prefix="zsharp-window-") as folder:
    root = Path(folder)
    project = root / "Studio"
    shutil.copytree(example, project, ignore=shutil.ignore_patterns("Packages", ".ztemp"))
    env = dict(os.environ, HOME=folder, XDG_DATA_HOME=folder, LOCALAPPDATA=folder,
               ZSHARP_SKIP_UPDATE_CHECK="1", ZSHARP_SKIP_ASSOCIATION_INSTALL="1",
               ZSHARP_PACKAGE_CACHE=str(root / "cache"), ZSHARP_SKIP_DESKTOP_INTEGRATION="1",
               ZSHARP_HUB_CONSOLE_ONLY="1")

    def run(*args, error=None):
        result = subprocess.run([binary, *args], env=env, cwd=project, timeout=15,
                                capture_output=True, text=True, encoding="utf-8")
        output = result.stdout + result.stderr
        if error is None:
            assert result.returncode == 0, (args, output)
        else:
            assert result.returncode != 0 and error in output, (args, error, output)
        return output

    main = project / "Main.zsharp"
    controls = project / "Controls.zsharp"
    settings = project / "project.zsettings"
    source = main.read_text(encoding="utf-8")
    handler = controls.read_text(encoding="utf-8")
    config = settings.read_text(encoding="utf-8")
    run("check", main)
    run("check", controls)
    run("package", "app", project, "Studio", "--unbytecode")
    package = project / "Packages" / "Studio.zapp"
    data = package.read_bytes()
    assert b".zsharp-bytecode/startup.zbc" in data
    assert b".zsharp-bytecode/modules/Controls.zsharp.zbc" in data
    with zipfile.ZipFile(package.with_name("Studio-unbytecoded.zapp")) as archive:
        for name in ("Main.zsharp", "Controls.zsharp", "Main.zss"):
            assert archive.read(name) == (project / name).read_bytes()

    for before, after, error in [
        ("titleBar: custom:", "titleBar: native:", None),
        ("titleBar: custom:", "titleBar: frameless:", "titleBar must be"),
        ("draggable: alive:", "draggable: dead:", None),
        ("windowControl: close:", "windowControl: restore:", None),
        ("windowControl: close:", "windowControl: toggleMaximize:", None),
        ("windowControl: close:", "windowControl: quit:", "windowControl must be"),
        ("windowControl: close:", "windowControl: close: draggable: alive:", "cannot be draggable"),
    ]:
        assert before in source
        main.write_text(source.replace(before, after), encoding="utf-8")
        run("check", main, error=error)
    main.write_text(source, encoding="utf-8")
    controls.write_text(handler.replace("import ZSharp.Window():", ""), encoding="utf-8")
    run("check", controls, error="requires import ZSharp.Window()")
    controls.write_text(handler, encoding="utf-8")
    settings.write_text(config.replace("2.0.0.0", "1.5.0.0"), encoding="utf-8")
    run("check", main, error="requires ZSharp: [2.0.0.0]")
    run("check", controls, error="requires ZSharp: [2.0.0.0]")

    settings.write_text(config.split("Window (")[0], encoding="utf-8")
    main.write_text("""zsharp = type.script
noticed room Test[] (
    import ZSharp.Window():
    noticed brain Start[] (
        try (
            Window.minimize():
        ) catch[Reason] (
            Print(Reason):
        )
    )
    noticed brain Commands[] (
        Window.maximize():
        Window.toggleMaximize():
        Window.restore():
        Window.close():
    )
)
""", encoding="utf-8")
    assert "requires a running native desktop window" in run("run", main)
    print("PASS: desktop window syntax, packaging, imports, version and missing window")
