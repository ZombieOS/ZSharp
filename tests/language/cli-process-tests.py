"""Exercise hosted Z# process arguments, child environments and failure handling."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


SETTINGS = """zsharp = type.settings
Project: "Process tests":
PID: "cli_process_test":
Version: [1.0.0.0]:
Authors: ["Z# Tests"]:
Description: "Child process regression":
ZSharp: [2.0.0.0]:
Dependencies ():
"""

CHILD = """import json, os, sys
from pathlib import Path
Path(sys.argv[1]).write_text(json.dumps({
    "args": sys.argv[3:],
    "parent": os.getenv("ZTEST_PARENT"),
    "override": os.getenv("ZTEST_OVERRIDE"),
    "extra": os.getenv("ZTEST_EXTRA"),
}), encoding="utf-8")
sys.exit(int(sys.argv[2]))
"""

ARGS = [
    "", "two words", "東京 🐍", 'embedded "quotes"', "trailing slash \\",
    'backslash\\"quote', "a=b=c", "--", "--help", "x&y", "$HOME", "%PATH%",
    "*", "; echo unexpected > shell-marker.txt", "$(echo unexpected)", "",
]


def literal(value):
    return json.dumps(value, ensure_ascii=False)


def exercise(binary, root):
    # Avoid copying the Windows Python loader away from its adjacent DLLs.
    python = Path(sys.executable)
    if os.name != "nt":
        python = root / "Python with spaces"
        try:
            python.symlink_to(sys.executable)
        except OSError:
            shutil.copy2(sys.executable, python)

    env = {k: v for k, v in os.environ.items() if not k.startswith("ZSHARP_")}
    env.pop("ZTEST_EXTRA", None)
    env.update(ZTEST_PARENT="inherited", ZTEST_OVERRIDE="original",
               HOME=str(root), LOCALAPPDATA=str(root), XDG_CONFIG_HOME=str(root),
               XDG_DATA_HOME=str(root), XDG_STATE_HOME=str(root),
               ZSHARP_SKIP_UPDATE_CHECK="1", ZSHARP_SKIP_DESKTOP_INTEGRATION="1",
               ZSHARP_SKIP_ASSOCIATION_INSTALL="1", PYTHONDONTWRITEBYTECODE="1")
    (root / "project.zsettings").write_text(SETTINGS, encoding="utf-8")
    child = root / "child probe.py"
    child.write_text(CHILD, encoding="utf-8")

    def arguments(output, code=0):
        return literal([str(child), str(root / output), str(code), *ARGS])

    def run(*args, error=None):
        result = subprocess.run([binary, *args], cwd=root, env=env, stdin=subprocess.DEVNULL,
                                capture_output=True, encoding="utf-8", errors="replace", timeout=30)
        if error:
            assert result.returncode > 0 and error in result.stderr + result.stdout, result
        else:
            assert result.returncode == 0, result
        return result.stdout.splitlines()

    def compile_script(name, body):
        source = f"""zsharp = type.script
noticed room Main[] (
    import ZSharp.CLI():
    noticed text Tool = {literal(str(python))}:
    noticed text() Good = {arguments("success.json")}:
    noticed text() Fail = {arguments("failure.json", 37)}:
    noticed text() Changed = {arguments("changed.json", 23)}:
    noticed text() After = {arguments("after.json")}:
    noticed text() Empty = []:
    noticed text() Override = ["ZTEST_OVERRIDE=two words=雪", "ZTEST_EXTRA=a=b=c"]:
    noticed text() Invalid = ["missing-equals"]:
    noticed text() NoName = ["=value"]:
    noticed text() Duplicate = ["ZTEST_EXTRA=one", "ZTEST_EXTRA=two"]:
    noticed number() Wrong = [1, 2]:
    noticed brain Start[] (
        {body}
    )
)
"""
        (root / (name + ".zsharp")).write_text(source, encoding="utf-8")
        run("compile", name + ".zsharp", "-o", name + ".zbc")

    compile_script("Launch", """
        CLI.check(Tool, Good):
        Print(CLI.run(Tool, Fail)):
        Print(CLI.runEnv(Tool, Changed, Override)):
        Print(CLI.run(Tool, After)):
    """)
    compile_script("Release", """
        CLI.check(Tool, Fail):
        File.write("release.txt", "must never publish"):
    """)
    compile_script("Recover", """
        try (
            CLI.check(Tool, Fail):
            Print("continued"):
        ) catch[Reason] (
            Print("caught"):
        ) finally (
            Print("cleanup"):
        )
        Print(CLI.run(Tool, After)):
    """)
    wrong_type = "requires an executable and text() arguments"
    invalid = {
        "Missing": ('CLI.run("zsharp-nonexistent-test-tool-bf20b3", Empty)', "could not start child process"),
        "EmptyTool": ('CLI.run("", Good)', "invalid executable"),
        "NonText": ("CLI.run(42, Good)", wrong_type),
        "StringArgs": ('CLI.run(Tool, "bad argument list")', wrong_type),
        "NumberArgs": ("CLI.run(Tool, Wrong)", wrong_type),
        "NumberEnv": ("CLI.runEnv(Tool, Good, Wrong)", wrong_type),
        "MissingEquals": ("CLI.runEnv(Tool, Good, Invalid)", "expects NAME=value"),
        "MissingName": ("CLI.runEnv(Tool, Good, NoName)", "expects NAME=value"),
        "DuplicateName": ("CLI.runEnv(Tool, Good, Duplicate)", "duplicate environment variable"),
    }
    for name, (expression, _) in invalid.items():
        compile_script(name, f"Print({expression}):")

    def check_record(name, override="original", extra=None):
        record = root / name
        data = json.loads(record.read_text(encoding="utf-8"))
        assert data == {"args": ARGS, "parent": "inherited", "override": override, "extra": extra}, data
        record.unlink()

    for mode, ext in (("run", ".zsharp"), ("run-bytecode", ".zbc")):
        output = run(mode, "Launch" + ext)
        assert output == ["37", "23", "0"], output
        check_record("success.json")
        check_record("failure.json")
        check_record("changed.json", "two words=雪", "a=b=c")
        check_record("after.json")
        release = root / "release.txt"
        release.write_bytes(b"last good release")
        run(mode, "Release" + ext, error="CLI.check: child exited with code 37")
        check_record("failure.json")
        assert release.read_bytes() == b"last good release"
        output = run(mode, "Recover" + ext)
        assert output == ["caught", "cleanup", "0"], output
        check_record("failure.json")
        check_record("after.json")
        for name, (_, reason) in invalid.items():
            run(mode, name + ext, error=reason)
            assert not (root / "success.json").exists(), f"{name} launched a child"
        assert not (root / "shell-marker.txt").exists()
    print("PASS: process arguments, isolated environments, status, failed release and recovery in source and bytecode.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    options = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="zsharp processes # ") as folder:
        exercise(options.binary.resolve(strict=True), Path(folder))
