"""Exercise the desktop kernel CLI without an external compiler, ISO tools or network."""

import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile


SETTINGS = """zsharp = type.settings
Project: "Kernel packaging test":
PID: "{pid}":
Version: [1.0.0.0]:
Authors: ["Z# Tests"]:
Description: "Freestanding CLI fixture":
ZSharp: [{version}]:
Dependencies (
{dependencies}
):
"""

LIBRARY = """zsharp = type.script
noticed room Math[] (
    noticed u64 Add[u64 Left, u64 Right] (feed(Left + Right):)
)
"""

HOSTED = """zsharp = type.script
noticed room Output[] (
    noticed brain Show[] (Print("Hosted output"):)
)
"""

KERNEL = """zsharp = type.script
noticed room Kernel[] (
    noticed brain Start[] (
        u64 Result = Function.call(mathlib.Math:Math:Add [1, 2]):
        Kernel.cpu.halt():
    )
)
"""


def check_kernel_packages(cli, root):
    env = {k: v for k, v in os.environ.items() if not k.startswith("ZSHARP_")}
    env.update(
        ZSHARP_KERNEL_PYTHON=sys.executable, ZSHARP_PACKAGE_CACHE=str(root / "cache"),
        ZSHARP_SKIP_UPDATE_CHECK="1", ZSHARP_SKIP_DESKTOP_INTEGRATION="1",
        ZSHARP_SKIP_ASSOCIATION_INSTALL="1", ZSHARP_HUB_CONSOLE_ONLY="1",
        PYTHONDONTWRITEBYTECODE="1",
    )
    for key in ("PROJECT", "PACKAGE", "PLAY_STATS"):
        env[f"ZSHARP_{key}_REGISTRY"] = str(root / f"{key}.json")

    def run(*args, error=None):
        result = subprocess.run([cli, *args], cwd=root, env=env, timeout=20,
                                capture_output=True, encoding="utf-8", errors="replace")
        output = result.stdout + result.stderr
        if error is None:
            assert result.returncode == 0, (args, output)
        else:
            assert result.returncode in (1, 2) and error in output, (args, error, output)
        return result.stdout

    version = "2.0.0.0" if "Z# 2." in run("--version") else "1.5.0.0"
    library = root / "Library #1"
    library.mkdir()
    (library / "Dependencies").mkdir()
    (library / "Dependencies/local.txt").write_text("local dependency data", encoding="utf-8")
    settings = library / "project.zsettings"
    settings.write_text(SETTINGS.format(pid="mathlib", version=version, dependencies=""), encoding="utf-8")
    source = library / "Math.zsharp"
    source.write_text(LIBRARY, encoding="utf-8")
    run("package", "pack", library, "Math", "--kernel")
    archive = library / "Packages/Math.zpackage"
    with zipfile.ZipFile(archive) as package:
        assert package.comment == b"ZSHARP-UNBYTECODED-1"
        assert set(package.namelist()) == {"project.zsettings", "Math.zsharp"}
        assert package.read("Math.zsharp") == source.read_bytes()
        assert package.read("project.zsettings") == settings.read_bytes()

    # Only freestanding code is allowed with --kernel. Failed replacement must
    # preserve the previous archive, and the hosted pack command must still work.
    original = archive.read_bytes()
    ignore = library / ".zignore"
    ignore.write_text("Math.zsharp\n", encoding="utf-8")
    run("package", "pack", library, "Math", "--kernel", error=".zignore")
    assert archive.read_bytes() == original
    ignore.unlink()
    source.write_text(HOSTED, encoding="utf-8")
    run("package", "pack", library, "Math.zpackage", "--kernel", error="Print")
    assert archive.read_bytes() == original
    run("package", "pack", library, "Hosted")
    with zipfile.ZipFile(library / "Packages/Hosted.zpackage") as hosted:
        assert hosted.read("Math.zsharp") == source.read_bytes()

    consumer = root / "Consumer"
    dependencies = consumer / "Dependencies"
    dependencies.mkdir(parents=True)
    settings = consumer / "project.zsettings"
    settings.write_text(SETTINGS.format(pid="consumer", version=version,
                                        dependencies=" mathlib:1.0.0.0"), encoding="utf-8")
    metadata = json.loads(run("kernel-settings", settings, "--json"))
    assert metadata["dependencies"] == [{"pid": "mathlib", "version": [1, 0, 0, 0]}]
    (dependencies / archive.name).write_bytes(original)
    resolve = ("kernel-dependencies", consumer, "--store-url", "https://127.0.0.1:1/")
    run(*resolve)
    cached = dependencies / "mathlib/1.0.0.0/Math.zsharp"
    assert cached.read_text(encoding="utf-8") == LIBRARY
    run(*resolve)
    main = consumer / "Main.zsharp"
    main.write_text(KERNEL, encoding="utf-8")
    generated = root / "kernel.c"
    run("kernel-emit", generated, "Main:Kernel:Start", "--kernel-package", "=mathlib",
        "--kernel-package", "mathlib=", f"Main={main}", f"mathlib/Math={cached}")
    assert "void zsharp_kernel_main(void)" in generated.read_text(encoding="utf-8")
    cached.write_text(LIBRARY.replace("+", "-"), encoding="utf-8")
    run(*resolve, error="cache")

    # ISO validation checks the bundled assets and descriptor before spawning tools.
    image = root / "Test image.iso"
    iso = ("package", "iso", consumer, image, "--cc", "missing-test-kernel-compiler")
    run(*iso, error="Kernel.zkern")
    (consumer / "Kernel.zkern").write_text('zsharp = type.kernel\nStart: "Main.zsharp":\n', encoding="utf-8")
    run(*iso, error="missing-test-kernel-compiler")
    assert not image.exists()
    run("package", "pack", consumer, "Invalid", "--kernel", error="Kernel.zkern")
    assert not (consumer / "Packages/Invalid.zpackage").exists()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="zsharp-kernel-") as temporary:
        check_kernel_packages(Path(sys.argv[1]).resolve(strict=True), Path(temporary))
    print("PASS: kernel source libraries, hosted pack, dependency verification and ISO validation.")
