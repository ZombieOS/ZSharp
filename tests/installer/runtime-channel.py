"""Isolate the Hub's on-disk preferences. No real update checks or installations."""
import os
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile


def main():
    binary = Path(sys.argv[1]).resolve()
    beta = sys.argv[2] == "ON"
    compare = Path(__file__).resolve().parents[2] / "native/rype/compare.py"
    source, expected = runpy.run_path(str(compare))["checks"]()
    with tempfile.TemporaryDirectory(prefix="zsharp-channel-") as tmp:
        base = Path(tmp)
        conf = base / "zsharp/updates.conf"
        conf.parent.mkdir()
        env = {k: v for k, v in os.environ.items() if not k.startswith("ZSHARP_")}
        env.update(HOME=tmp, XDG_CONFIG_HOME=tmp, ZSHARP_SKIP_UPDATE_CHECK="1",
                   ZSHARP_SKIP_DESKTOP_INTEGRATION="1", ZSHARP_SKIP_ASSOCIATION_INSTALL="1",
                   ZSHARP_PROJECT_REGISTRY=str(base/"projects.json"),
                   ZSHARP_PACKAGE_REGISTRY=str(base/"packages.json"),
                   ZSHARP_PLAY_STATS_REGISTRY=str(base/"stats.json"))
        def launch(*args):
            p = subprocess.run([binary, *args], env=env, text=True, capture_output=True,
                               cwd=tmp, timeout=30)
            assert p.returncode == 0, (args, p.stdout, p.stderr)
            return p.stdout.splitlines()

        (base/"project.zsettings").write_text(
            'zsharp = type.settings\nProject: "Channel":\nPID: "channel_test":\n'
            'Version: [1.0.0.0]:\nAuthors: ["Z#"]:\nDescription: "Local tests":\n'
            'ZSharp: [2.0.0.0]:\nDependencies (\n):\n', encoding="utf-8")
        (base/"Checks.zsharp").write_text(source, encoding="utf-8")
        version = launch("--version")
        launch("compile", "Checks.zsharp", "-o", "Checks.zbc")
        for settings, enabled in [
            (None, False),
            ("automatic_beta_updates=1\n", False),
            ("beta_updates=1junk\n", False),
            ("beta_updates=2\n", False),
            ("automatic_updates=0\nbeta_updates=1\nautomatic_beta_updates=0\n", True),
            ("beta_updates=1\r\nautomatic_beta_updates=1\r\n", True),
            ("beta_updates=0\nautomatic_beta_updates=1\n", False),
        ]:
            if settings is not None:
                conf.write_bytes(settings.encode())
            before = conf.read_bytes() if conf.is_file() else None
            info = launch("runtime-info")
            mode = "ZVM: C23"
            if beta:
                mode += (" + RYPE (experimental integer remainder)" if enabled
                         else " (RYPE inactive, beta updates off)")
            assert info == [mode], (settings, info, mode)
            assert launch("--version") == version
            assert launch("run", "Checks.zsharp") == expected
            assert launch("run-bytecode", "Checks.zbc") == expected
            assert before == (conf.read_bytes() if conf.is_file() else None)
        print(f"Passed seven channel states with {len(expected)} source and bytecode checks each")


if __name__ == "__main__":
    main()
