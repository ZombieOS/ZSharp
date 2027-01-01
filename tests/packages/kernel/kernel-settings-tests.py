"""Validate freestanding settings through the real native Unicode-safe CLI."""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile


VALID = '''zsharp = type.settings
Project: "Owned Unicode settings ☃":
PID: "kernel_settings_test":
Version: [1.0.0.0]:
Authors: ["Z# Tests"]:
Description: "Window XR Native are harmless words inside quoted metadata.":
ZSharp: [{version}]:
Dependencies (
):
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    options = parser.parse_args()
    binary = options.binary.resolve(strict=True)
    checks = 0
    with tempfile.TemporaryDirectory(prefix="zsharp-kernel-settings-") as temporary:
        root = Path(temporary)
        project = root / "project with spaces # Ω 日本語"
        project.mkdir()
        settings = project / "project.zsettings"
        environment = {key: value for key, value in os.environ.items() if not key.startswith("ZSHARP_")}
        for key, folder in (("XDG_CONFIG_HOME", "config"), ("XDG_DATA_HOME", "data"),
                            ("XDG_CACHE_HOME", "cache"), ("XDG_STATE_HOME", "state")):
            environment[key] = str(root / folder)
        environment.update({"ZSHARP_SKIP_UPDATE_CHECK": "1", "ZSHARP_SKIP_DESKTOP_INTEGRATION": "1",
            "ZSHARP_SKIP_ASSOCIATION_INSTALL": "1", "ZSHARP_PROJECT_REGISTRY": str(root / "projects.json"),
            "ZSHARP_PACKAGE_REGISTRY": str(root / "packages.json"), "ZSHARP_PLAY_STATS_REGISTRY": str(root / "playtime.json"),
            "PYTHONDONTWRITEBYTECODE": "1"})
        version_result = subprocess.run([str(binary), "--version"], env=environment,
            capture_output=True, text=True, timeout=15)
        assert version_result.returncode == 0, version_result.stderr
        version = re.search(r"\b(\d+)\.(\d+)\.(\d+)\.(\d+)\b", version_result.stdout)
        assert version, version_result.stdout
        current = tuple(map(int, version.groups()))
        assert current >= (1, 5, 0, 0), current
        accepted = VALID.format(version=".".join(map(str, current)))
        future = list(current)
        future[3] += 1

        def check(label, source, diagnostic=None):
            nonlocal checks
            payload = source if isinstance(source, bytes) else source.encode("utf-8")
            settings.write_bytes(payload)
            result = subprocess.run([str(binary), "kernel-settings", str(settings)], cwd=root,
                env=environment, capture_output=True, text=True, encoding="utf-8", timeout=15)
            assert result.returncode >= 0, (label, "native crash", result.returncode)
            output = result.stdout + result.stderr
            if diagnostic is None:
                assert result.returncode == 0 and "freestanding kernel settings accepted" in output, (label, output)
            else:
                assert result.returncode != 0 and diagnostic in output, (label, diagnostic, output)
            assert settings.read_bytes() == payload, (label, "settings input was changed")
            checks += 1

        check("Unicode path and metadata", accepted)
        check("comments and metadata cannot spoof hosted options", accepted.replace(
            'PID: "kernel_settings_test":', '// Window (Startup: "Bad.zsharp":):\nPID: "kernel_settings_test":'))
        check("minimum supported version", VALID.format(version="1.5.0.0"))
        check("pre-kernel version", VALID.format(version="1.4.99.99"), "1.5.0.0")
        check("future compiler revision", VALID.format(version=".".join(map(str, future))), "newer than this compiler")
        check("source dependencies accepted", accepted.replace("Dependencies (\n):", "Dependencies (\nhelper:1.0.0.0\n):"))
        settings.write_text(accepted.replace("Dependencies (\n):", "Dependencies (\nhelper:1.2.3.4\n):"), encoding="utf-8")
        metadata = subprocess.run([str(binary), "kernel-settings", str(settings), "--json"], env=environment,
            capture_output=True, text=True, encoding="utf-8", timeout=15)
        assert metadata.returncode == 0, metadata.stderr
        assert json.loads(metadata.stdout) == {"pid": "kernel_settings_test", "name": "Owned Unicode settings ☃",
            "version": [1, 0, 0, 0], "zsharp": list(current), "dependencies": [{"pid": "helper", "version": [1, 2, 3, 4]}]}
        checks += 1
        for hosted in ('Icon: "icon.png":', 'Window (StartScene: "Main.zscene":):', 'AllowedDevices (Linux: true: XR: false:):',
                       'XR (required: false:):', 'LaunchAtStart: dead:', 'LaunchAtStart: alive:',
                       'Native[JSON] ([{"platform":"linux-x86_64","start":"Main.zsharp"}]):',
                       'Splash[JSON] ([])'):
            check("reject hosted " + hosted.split()[0], accepted + hosted + "\n", "hosted setting")
        check("safe PID rejects normalization", accepted.replace('"kernel_settings_test"', '"has spaces"'), "PID")
        check("safe PID rejects uppercase", accepted.replace('"kernel_settings_test"', '"BadPID"'), "lowercase")
        check("safe PID rejects paths", accepted.replace('"kernel_settings_test"', '"../escape"'), "PID")
        check("complete grammar requires Authors", accepted.replace('Authors: ["Z# Tests"]:\n', ''), "must define")
        check("complete grammar rejects duplicate fields", accepted + 'PID: "duplicate":\n', "duplicate PID")
        check("complete grammar rejects unknown fields", accepted + 'Unknown: "value":\n', "unknown project setting")
        check("settings header is mandatory", accepted.replace("type.settings", "type.script"), "expected 'settings'")
        check("NUL cannot hide trailing input", accepted.encode() + b"\0Window():", "NUL")
        check("NUL in metadata is rejected", accepted.replace("Owned Unicode", "Owned\0Unicode"), "NUL")
        exact = accepted.encode()
        exact += b"//" + b"x" * (1024 * 1024 - len(exact) - 2)
        check("exactly 1 MiB settings", exact)
        check("over 1 MiB settings", exact + b"x", "1 MiB")
        for arguments, diagnostic in (([], "use"), ([str(root / "missing.zsettings")], "cannot read"),
                                      ([str(settings), "extra"], "use")):
            result = subprocess.run([str(binary), "kernel-settings", *arguments], env=environment,
                capture_output=True, text=True, timeout=15)
            assert result.returncode != 0 and diagnostic in result.stdout + result.stderr, result
            checks += 1
    print(f"Kernel settings native regressions passed: {checks} public CLI checks")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
