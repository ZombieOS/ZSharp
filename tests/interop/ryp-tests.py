"""Test RYPE ABI 1 through real Z# projects without installing a RYPE compiler."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


SUFFIX = {"win32": ".dll", "darwin": ".dylib"}.get(sys.platform, ".so")
SETTINGS = """zsharp = type.settings
Project: "RYPE tests":
PID: "ryp_tests":
Version: [1.0.0.0]:
Authors: ["Z# Tests"]:
Description: "Native RYPE ABI fixture":
ZSharp: [2.0.0.0]:
Dependencies ():
"""
IMPORT = "import ryp:ryp_tests.Rype.Utilities():"
CALLS = """
  function Alias = ryp:Rype.Utilities:Integer:
  number Exact = Function.call(Alias[9007199254740993]):
  Print(Exact):
  Print(Exact + 1):
  Print(Function.call(ryp:Rype.Utilities:Integer[-23])):
  Print(Function.call(ryp:ryp_tests.Rype.Utilities:Text["hello Z#"])):
  Print(Function.call(ryp:Rype.Utilities:Text["0012"])):
  Print(Function.call(ryp:Rype.Utilities:Text[alive])):
  Print(Function.call(ryp:Rype.Utilities:Text[dead])):
  Print(Function.call(ryp:Rype.Utilities:Nil[null]) == null):
  Function.call(ryp:Rype.Utilities:Void):
"""
OUTPUT = ["9007199254740993", "9007199254740994", "-23", "hello Z#", "0012", "1", "0", "alive"]


def exercise(vm, fixture, temp):
    root = temp / "project with spaces"
    library = root / "Rype" / ("Utilities.zryp" + SUFFIX)
    library.parent.mkdir(parents=True)
    shutil.copyfile(fixture, library)
    settings = root / "project.zsettings"
    settings.write_text(SETTINGS, encoding="utf-8")
    env = dict(os.environ, HOME=str(temp), LOCALAPPDATA=str(temp), APPDATA=str(temp),
               XDG_DATA_HOME=str(temp), XDG_CONFIG_HOME=str(temp),
               ZSHARP_SKIP_UPDATE_CHECK="1", ZSHARP_SKIP_ASSOCIATION_INSTALL="1",
               ZSHARP_SKIP_DESKTOP_INTEGRATION="1", ZSHARP_HUB_CONSOLE_ONLY="1")

    def script(body, imports=IMPORT):
        (root / "Main.zsharp").write_text(f"""zsharp = type.script
noticed room Main[] (
 {imports}
 noticed number() Samples = [1, 2]:
 noticed brain Start[] (
  {body}
 )
)
""", encoding="utf-8")

    def run(*args, error=None):
        result = subprocess.run([vm, *args], cwd=root, env=env, timeout=20,
                                capture_output=True, text=True, encoding="utf-8", errors="replace")
        output = result.stdout + result.stderr
        if error is None:
            assert result.returncode == 0, (args, output)
        else:
            assert result.returncode != 0 and error.lower() in output.lower(), (args, error, output)
        return result.stdout.splitlines()

    # Ship just the shared object. Compilation must not require RYPE sources.
    script(CALLS)
    run("compile", "Main.zsharp", "-o", "Main.zbc")
    for args in (("run", "Main.zsharp"), ("run-bytecode", "Main.zbc")):
        lines = run(*args)
        assert lines == OUTPUT, (args, lines)

    # Catching a RYPE error must free its diagnostic and leave the module usable.
    script("""
  try (
    Function.call(ryp:Rype.Utilities:Missing):
  ) catch[Failure] (
    Print(Function.call(ryp:Rype.Utilities:Integer[42])):
  )
""")
    assert run("run", "Main.zsharp") == ["42"]
    script('object Instance = Foreign.new(ryp:Rype.Utilities []):')
    run("check", "Main.zsharp", error="RYPE")

    for call, diagnostic in (
        ("Missing", "unknown public RYPE function"),
        ("Integer[1, 2]", "incorrect RYPE argument count"),
        ("Text[Samples]", "RYPE"),
        ("Invalid", "RYPE"),
    ):
        script(f"Print(Function.call(ryp:Rype.Utilities:{call})):")
        run("run", "Main.zsharp", error=diagnostic)

    direct = "Print(Function.call(ryp:Rype.Utilities:Integer[42])):"
    script(direct, imports="")
    run("check", "Main.zsharp", error="import")
    script('Print("unused"):', imports="import ZSharp.Browser(): " + IMPORT)
    run("check", "Main.zsharp", error="browser")
    script(direct)
    settings.write_text(SETTINGS.replace("2.0.0.0", "1.5.0.0"), encoding="utf-8")
    run("check", "Main.zsharp", error="2.0.0.0")
    settings.write_text(SETTINGS, encoding="utf-8")

    # Resolve a binary-only module in an offline dependency. The same module
    # path in the consuming project should never win over the dependency PID.
    dependency = temp / "library"
    (dependency / "Rype").mkdir(parents=True)
    shutil.copyfile(fixture, dependency / "Rype" / library.name)
    (dependency / "project.zsettings").write_text(SETTINGS.replace("ryp_tests", "numbers"), encoding="utf-8")
    run("package", "pack", dependency, "Numbers")
    (root / "Dependencies").mkdir(exist_ok=True)
    shutil.copyfile(dependency / "Packages/Numbers.zpackage", root / "Dependencies/Numbers.zpackage")
    settings.write_text(SETTINGS.replace("Dependencies ():", "Dependencies ( numbers:1.0.0.0: ):"), encoding="utf-8")
    library.write_bytes(b"not a native library")
    script("Print(Function.call(ryp:numbers.Rype.Utilities:Integer[93])):",
           imports="import ryp:numbers.Rype.Utilities():")
    assert run("run", "Main.zsharp") == ["93"]
    settings.write_text(SETTINGS, encoding="utf-8")
    script(direct)
    run("run", "Main.zsharp", error=library.name)
    library.unlink()
    run("check", "Main.zsharp", error="not found")
    # A source marker passes project checks but cannot replace the library.
    (library.parent / "Utilities.ryp").write_text("// Source only.\n", encoding="utf-8")
    run("check", "Main.zsharp")
    run("run", "Main.zsharp", error=library.name)
    print("RYPE source, bytecode, callbacks, ABI values, errors and project checks passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("vm", type=Path)
    parser.add_argument("fixture", type=Path)
    options = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="zsharp-ryp-") as directory:
        exercise(options.vm.resolve(strict=True), options.fixture.resolve(strict=True), Path(directory))
