"""Test Windows package staging, cache reuse, repair, and uninstall near MAX_PATH."""

import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import uuid


VERSION = "1.0.0.0"
FORCED_FAILURE = "forced window launch failure"


def extended_path(path):
    path = str(path)
    if path.startswith("\\\\"):
        return Path("\\\\?\\UNC\\" + path[2:])
    return Path("\\\\?\\" + path)


def isolated_environment(root, cache):
    env = {key: value for key, value in os.environ.items() if not key.upper().startswith("ZSHARP_")}
    for directory in ("Desktop", "Local", "Roaming"):
        (root / directory).mkdir()
    env.update(
        LOCALAPPDATA=str(root / "Local"),
        APPDATA=str(root / "Roaming"),
        ZSHARP_DESKTOP_DIRECTORY=str(root / "Desktop"),
        ZSHARP_PACKAGE_CACHE=str(cache),
        ZSHARP_PROJECT_REGISTRY=str(root / "projects.json"),
        ZSHARP_PACKAGE_REGISTRY=str(root / "packages.json"),
        ZSHARP_PLAY_STATS_REGISTRY=str(root / "playtime.json"),
        ZSHARP_SKIP_DESKTOP_INTEGRATION="1",
        ZSHARP_SKIP_ASSOCIATION_INSTALL="1",
        ZSHARP_SKIP_UPDATE_CHECK="1",
        ZSHARP_DISABLE_PROJECT_STARTS="1",
        ZSHARP_HUB_CONSOLE_ONLY="1",
        ZSHARP_WINDOW_FORCE_FAILURE="1",
    )
    return env


def run(binary, root, env, *arguments, answer=None):
    result = subprocess.run(
        [binary, *arguments], cwd=root, env=env, input=answer, capture_output=True,
        text=True, encoding="utf-8", errors="replace", timeout=20,
    )
    return result.returncode, result.stdout + result.stderr


def write_project(project, pid):
    fixture = Path(__file__).resolve().parents[1] / "fixtures" / "package"
    project.mkdir()
    settings = (fixture / "project.zsettings").read_text(encoding="utf-8")
    settings = settings.replace('"package_test"', f'"{pid}"')
    settings = settings.replace('"Packaged Window Test"', f'"Windows Package Paths {pid}"')
    settings = settings.replace("Version: [1.0.1.2]:", f"Version: [{VERSION}]:")
    (project / "project.zsettings").write_text(settings, encoding="utf-8")
    shutil.copyfile(fixture / "Main.zsharp", project / "Main.zsharp")


def check_package(binary, root, env, package, cache, relative, payload, startup):
    digest = hashlib.sha256(package.read_bytes()).hexdigest()
    cache_root = extended_path(cache / digest)
    asset = cache_root / relative
    marker = cache_root / ".zsharp-package-complete"

    def open_package():
        status, output = run(binary, root, env, "open", package)
        # Force the window to stop only after extraction and startup selection.
        assert status == 1 and startup in output and FORCED_FAILURE in output, output
        assert asset.read_bytes() == payload, asset
        assert marker.is_file(), marker
        leftovers = list(cache_root.rglob("*.zsharp-tmp-*"))
        assert not leftovers, leftovers

    open_package()
    timestamps = {}
    for path in (asset, marker):
        os.utime(path, ns=(path.stat().st_atime_ns, 1_650_000_000_123_456_789))
        timestamps[path] = path.stat().st_mtime_ns
    open_package()
    for path, previous in timestamps.items():
        assert path.stat().st_mtime_ns == previous, path

    asset.write_bytes(b"invalid cached data")
    open_package()
    status, output = run(binary, root, env, "uninstall", package, answer="yes\n")
    assert status == 0 and "Uninstall completed." in output, output
    assert not cache_root.exists() and not package.exists(), cache_root
    print(f"{package.name} passed at {len(str(cache / digest / relative))} characters")


def check_case(binary, root, deep):
    root.mkdir()
    pid = f"zs_long_{uuid.uuid4().hex[:12]}"
    # Leave the startup file below MAX_PATH while exercising long asset paths.
    padding = 194 - len(str(root / "cache" / pid / VERSION / ("f" * 64)))
    assert padding >= 0, f"Temporary path is too long for the test fixture: {root}"
    cache = root / ("cache" + "x" * padding)
    version_cache = cache / pid / VERSION
    projected = version_cache / ("f" * 64)
    if deep:
        relative = Path("Assets") / ("d" * 62) / ("e" * 55) / "payload.bin"
        assert len(str(projected / relative.parent)) > 260
    else:
        # Match the reported staging failure at a 244-character final path.
        extra = 244 - len(str(projected / "Assets" / "x.bin"))
        relative = Path("Assets") / ("x" * (extra + 1) + ".bin")
        assert len(str(projected / relative)) == 244
    project = root / "source"
    write_project(project, pid)
    source_asset = project / relative
    source_asset.parent.mkdir(parents=True)
    payload = bytes(range(256)) * 17
    source_asset.write_bytes(payload)
    env = isolated_environment(root, cache)
    status, output = run(binary, root, env, "package", "app", project, "LongPaths", "--unbytecode")
    assert status == 0, output
    leftovers = list(project.rglob("*.zsharp-tmp-*"))
    assert not leftovers, leftovers
    for filename, startup in (
        ("LongPaths-unbytecoded.zapp", "running unbytecoded source startup"),
        ("LongPaths.zapp", "running bytecoded startup"),
    ):
        check_package(binary, root, env, project / "Packages" / filename, version_cache, relative, payload, startup)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    args = parser.parse_args()
    if sys.platform != "win32":
        print("Windows package path regression requires Windows.")
        return 77
    binary = args.binary.resolve(strict=True)
    root = Path(tempfile.mkdtemp(prefix="zs-path-")).resolve()
    try:
        check_case(binary, root / "near", deep=False)
        check_case(binary, root / "deep", deep=True)
    finally:
        shutil.rmtree(extended_path(root))
    return 0


if __name__ == "__main__":
    sys.exit(main())
