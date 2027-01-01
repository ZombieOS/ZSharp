"""Exercise project-local pip and packaged Python calls without an index or display."""

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile


def wheel(directory, name, version, dependency=False):
    path = directory / f"{name}-{version}-py3-none-any.whl"
    info = f"{name}-{version}.dist-info"
    files = {
        f"{name}/__init__.py": f'VERSION = "{version}"\n',
        f"{info}/METADATA": f"Metadata-Version: 2.1\nName: {name}\nVersion: {version}\n",
        f"{info}/WHEEL": "Wheel-Version: 1.0\nRoot-Is-Purelib: true\nTag: py3-none-any\n",
    }
    if dependency:
        files[f"{name}/__init__.py"] += "import zspipdep\nVERSION += '/' + zspipdep.VERSION\n"
        files[f"{info}/METADATA"] += "Requires-Dist: zspipdep==3.0\n"
    files[f"{info}/RECORD"] = "".join(f"{file},,\n" for file in [*files, f"{info}/RECORD"])
    with zipfile.ZipFile(path, "w") as archive:
        for filename, data in files.items():
            archive.writestr(filename, data)
    return path


def main(binary, root):
    project = root / "project with spaces"
    modules = project / "Python"
    modules.mkdir(parents=True)
    fixture = Path(__file__).resolve().parents[1] / "fixtures" / "package"
    shutil.copyfile(fixture / "Main.zsharp", project / "Main.zsharp")
    settings = (fixture / "project.zsettings").read_text(encoding="utf-8")
    (project / "project.zsettings").write_text(
        settings.replace("ZSharp: [1.0.1.0]", "ZSharp: [2.0.0.0]"), encoding="utf-8")
    (project / "Probe.zsharp").write_text('''zsharp = type.script
noticed room Probe[] (
 import py:package_test.Python.Utilities():
 noticed brain Start[] (
  text Result = Function.call(py:Python.Utilities:versions []):
  Print(Result):
 )
)
''', encoding="utf-8")
    (modules / "Utilities.py").write_text('''from zsharp import export
import zspipdemo

@export
def versions():
    return "installed=" + zspipdemo.VERSION
''', encoding="utf-8")
    wheels = root / "local wheels"
    wheels.mkdir()
    wheel(wheels, "zspipdep", "3.0")
    wheel(wheels, "zspipdemo", "1.0", dependency=True)
    env = dict(os.environ, HOME=str(root), LOCALAPPDATA=str(root), APPDATA=str(root),
               XDG_DATA_HOME=str(root), XDG_CONFIG_HOME=str(root), XDG_CACHE_HOME=str(root),
               ZSHARP_PACKAGE_CACHE=str(root / "cache"), ZSHARP_SKIP_UPDATE_CHECK="1",
               ZSHARP_SKIP_DESKTOP_INTEGRATION="1", ZSHARP_SKIP_ASSOCIATION_INSTALL="1",
               ZSHARP_HUB_CONSOLE_ONLY="1", ZSHARP_WINDOW_FORCE_FAILURE="1",
               PIP_CONFIG_FILE=os.devnull, PIP_NO_INDEX="1", PIP_DISABLE_PIP_VERSION_CHECK="1",
               PYTHONDONTWRITEBYTECODE="1")
    for key in ("PROJECT", "PACKAGE", "PLAY_STATS"):
        env[f"ZSHARP_{key}_REGISTRY"] = str(root / f"{key}.json")

    def run(*args, cwd=project, fail=False):
        result = subprocess.run([binary, *args], cwd=cwd, env=env, capture_output=True,
                                text=True, encoding="utf-8", errors="replace", timeout=60)
        if args == ("pip", "--version") and "No module named pip" in result.stderr:
            print("Selected Python lacks pip, skipping project dependency tests.")
            raise SystemExit(77)
        assert (result.returncode > 0 if fail else result.returncode == 0), result
        return result.stdout + result.stderr if fail else result.stdout

    run("pip", "--version")
    install = ("pip", "install", "--no-index", "--find-links", wheels)
    run(*install, "zspipdemo", cwd=root, fail=True)
    run(*install, "--target", root / "escaped", "zspipdemo", fail=True)
    assert not (root / "escaped").exists()
    run(*install, "zspipdemo", cwd=modules)
    pins = project / ".zpip/requirements.txt"
    assert not (modules / ".zpip").exists()
    assert set(pins.read_text().splitlines()) == {"zspipdemo==1.0", "zspipdep==3.0"}
    assert "zspipdemo" in run("pip", "list")
    assert "1.0" in run("pip", "show", "zspipdemo")
    assert "installed=1.0/3.0" in run("run", "Probe.zsharp")

    upgrade = wheel(wheels, "zspipdemo", "2.0", dependency=True)
    run(*install, "zspipdemo")
    assert "1.0" in run("pip", "show", "zspipdemo")
    run(*install, upgrade)
    frozen = run("pip", "freeze").splitlines()
    assert sorted(frozen) == ["zspipdemo==2.0", "zspipdep==3.0"], frozen
    run(*install, "zspipdemo==9.0", fail=True)
    conflict = wheel(wheels, "zspipdep", "4.0")
    assert "requires zspipdep" in run(*install, conflict, fail=True)
    assert sorted(pins.read_text().splitlines()) == sorted(frozen)
    assert "installed=2.0/3.0" in run("run", "Probe.zsharp")

    # A fresh checkout contains the versions but no downloaded files.
    second = root / "checkout"
    (second / ".zpip").mkdir(parents=True)
    shutil.copyfile(project / "project.zsettings", second / "project.zsettings")
    shutil.copyfile(pins, second / ".zpip/requirements.txt")
    run(*install, "zspipdep", cwd=second, fail=True)
    run(*install, "-r", ".zpip/requirements.txt", cwd=second)
    assert run("pip", "freeze", cwd=second).splitlines() == frozen
    run("pip", "uninstall", "-y", "zspipdemo", cwd=second)
    assert "zspipdemo" not in run("pip", "freeze", cwd=second)
    assert run("pip", "freeze").splitlines() == frozen
    shutil.rmtree(second)

    cache = project / ".zpip/site-packages/zspipdemo/__pycache__"
    cache.mkdir(exist_ok=True)
    (cache / "stale.pyc").write_bytes(b"stale")
    run("package", "app", ".", "Offline", "--unbytecode")
    for package in (project / "Packages").glob("*.zapp"):
        package.rename(root / package.name)
    run("pip", "uninstall", "-y", "zspipdemo")
    assert "zspipdemo" not in run("pip", "freeze")
    assert not (project / ".zpip/site-packages/zspipdemo").exists()
    shutil.rmtree(project)
    shutil.rmtree(wheels)

    # Exercise the extracted app without needing a graphics backend in CI.
    with zipfile.ZipFile(root / "Offline-unbytecoded.zapp") as source:
        assert not any("__pycache__/" in f or f.endswith("/direct_url.json") for f in source.namelist())
        source.extractall(root / "source")
    assert "installed=2.0/3.0" in run("run", "Probe.zsharp", cwd=root / "source")
    output = run("open", root / "Offline.zapp", cwd=root, fail=True)
    assert "forced window launch failure" in output, output
    (probe,) = (root / "cache").rglob("Probe.zsharp.zbc")
    assert "installed=2.0/3.0" in run("run-bytecode", probe, cwd=root)
    print("Project pip, Python imports and packaged dependencies passed.")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="zpip-") as temporary:
        main(Path(sys.argv[1]).resolve(strict=True), Path(temporary).resolve())
