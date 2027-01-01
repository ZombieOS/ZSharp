"""Run failing source and bytecode with an isolated report directory."""

from datetime import datetime
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


cli = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory(prefix="zsharp-runtime-reports-") as directory:
    root = Path(directory)
    home = root / "home"
    home.mkdir()
    project = root / "project"
    project.mkdir()
    env = dict(os.environ, LOCALAPPDATA=str(home), HOME=str(home), XDG_DATA_HOME=str(home),
               ZSHARP_SKIP_UPDATE_CHECK="1", ZSHARP_SKIP_DESKTOP_INTEGRATION="1",
               ZSHARP_RUNTIME_REPORT_TEST_SECRET="secret-that-must-stay-in-the-environment")
    if os.name == "nt":
        data = home / "ZombieOS" / "ZSharp"
    elif sys.platform == "darwin":
        data = home / "Library" / "Application Support" / "ZSharp"
    else:
        data = home / "zsharp"
    logs = data / "report_test" / "logs"
    settings = project / "project.zsettings"
    settings.write_text('''zsharp = type.settings
Project: "Runtime Reports":
PID: "report_test":
Version: [1.0.0.0]:
Authors: ["Test"]:
Description: "Runtime reports":
ZSharp: [1.0.0.0]:
Dependencies ():
''', encoding="utf-8")
    source = project / "Main.zsharp"
    bytecode = project / "Main.zbc"

    def run(*args, expected):
        result = subprocess.run([str(cli), *map(str, args)], cwd=project, env=env,
                                capture_output=True, text=True, timeout=12)
        assert result.returncode == expected, (args, result.stdout, result.stderr)
        return result

    def script(body):
        source.write_text(f"""zsharp = type.script
noticed room Main[] (
    noticed brain Start[] (
{body}
    )
)
""", encoding="utf-8")

    script('        Print("ok"):')
    assert run("run", source, expected=0).stdout.strip() == "ok"
    assert not list(logs.glob("*.log"))
    script("        Print(1 / 0):")
    run("compile", source, "-o", bytecode, expected=0)
    version = run("--version", expected=0).stdout.strip()
    results = (run("run", source, expected=1), run("run-bytecode", bytecode, expected=1))
    files = sorted(logs.glob("*.log"))
    assert len(files) in (1, 2), files
    logs_text = "".join(path.read_text(encoding="utf-8") for path in files)
    assert "Project: report_test\nEntry: Main.zsharp" in logs_text, logs_text
    assert "Project: report_test\nEntry: Main.zbc" in logs_text, logs_text
    assert logs_text.count(version + " | ") == 2, logs_text
    assert logs_text.count("at Main.Start (Main.zsharp:4:9)") == 2, logs_text
    assert env["ZSHARP_RUNTIME_REPORT_TEST_SECRET"] not in logs_text, logs_text
    for path in files:
        assert re.fullmatch(r"\d{6}-\d{4}-\d{2}-\d{2}\.log", path.name), path
        stamp = datetime.strptime(path.stem, "%H%M%S-%Y-%m-%d")
        assert abs((datetime.now() - stamp).total_seconds()) < 30, path
        assert any(path.name in result.stderr and "Crash log:" in result.stderr for result in results)
print("Source and compiled runtime reports passed")
