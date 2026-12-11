"""Check target-specific project paths through the public packaging command."""

import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zipfile


SETTINGS = """zsharp = type.settings
Project: "Build attributes test":
PID: "build_attributes_test":
Version: [1.0.0.0]:
Authors: ["Z# Tests"]:
Description: "Target-specific package fixtures.":
ZSharp: [1.5.0.0]:
Dependencies (
 zsharpgame:1.0.0.2
):
AllowedDevices (
 Windows: true:
 Linux: true:
 Android: true:
 XR: true:
):
Window (
 StartScene: "Scenes/Main.zscene":
):
"""

SCENE = """zsharp = type.scene
noticed scene Main[] (
 scene Main (
  background: #000000:
 )
 objects[JSON] (
  {placements}
 )
)
"""

ATTACHMENT = """zsharp = type.script
noticed room Attached[] (
 noticed Attr[description]:
 noticed brain Start[] (
  Print(Attr[description]):
 )
)
"""

HELPER = """zsharp = type.script
noticed room Shared[] (
 noticed brain Check[] (
  Print("selected helper"):
 )
)
"""


def compiled_names(path, embedded=None, android=None):
    with path.open("rb") as package:
        assert package.read(8) == b"ZSPKG1\r\n", path

        def read_number(format):
            return struct.unpack(format, package.read(struct.calcsize(format)))[0]

        package.read(4 + 4 + 4 * 4)
        for _ in range(2):
            package.read(read_number("<I"))
        names = set()
        for index in range(read_number("<I")):
            name = package.read(read_number("<I")).decode("utf-8")
            names.add(name)
            size = read_number("<Q")
            package.seek(32, os.SEEK_CUR)
            if embedded is not None and name == ".zsharp-targets/SXR.zgame":
                assert index == 0
                embedded.write_bytes(package.read(size))
            elif android is not None and name == ".zsharp-targets/Android.zgame":
                assert index == (1 if ".zsharp-targets/SXR.zgame" in names else 0)
                android.write_bytes(package.read(size))
            else:
                package.seek(size, os.SEEK_CUR)
        assert not package.read(1), path
        return names


def main():
    cli = Path(sys.argv[1]).resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="zsharp-attributes-") as temporary:
        root = Path(temporary)
        project = root / "project with spaces #"
        project.mkdir()

        def write(relative, contents):
            path = project / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(contents, encoding="utf-8")

        write("project.zsettings", SETTINGS)
        write("Scenes/Main.zscene", SCENE.format(placements="[]"))
        write("Scripts/Main.zsharp", "zsharp = type.script\nnoticed room Main[] ()\n")
        write("Scripts/Discord.zsharp", HELPER)
        write(".zignore", "/scratch.txt\n")
        write("scratch.txt", "skip on every platform\n")
        rule = "Scripts/Discord.zsharp zsharp-exclude-build=(SXR) // only standalone Quest\n"
        write(".zattributes", rule)
        env = dict(
            os.environ, ZSHARP_SKIP_UPDATE_CHECK="1", ZSHARP_SKIP_ASSOCIATION_INSTALL="1",
            ZSHARP_SKIP_DESKTOP_INTEGRATION="1", ZSHARP_HUB_CONSOLE_ONLY="1",
            ZSHARP_PROJECT_REGISTRY=str(root / "projects.json"),
            ZSHARP_PACKAGE_REGISTRY=str(root / "packages.json"),
            ZSHARP_PLAY_STATS_REGISTRY=str(root / "playtime.json"),
            ZSHARP_PACKAGE_CACHE=str(root / "package-cache"),
        )
        compiled = project / "Packages/Build.zgame"
        source = project / "Packages/Build-unbytecoded.zgame"
        discord_source = "Scripts/Discord.zsharp"
        discord_bytecode = ".zsharp-bytecode/modules/Scripts/Discord.zsharp.zbc"

        def package(*options, error=None, folder=project):
            args = [cli, "package", "game", folder, "Build", *options]
            result = subprocess.run(args, cwd=root, env=env, text=True, capture_output=True, timeout=20)
            if error is None:
                assert result.returncode == 0, (args, result.stdout, result.stderr)
            else:
                assert result.returncode > 0 and error in result.stderr, (args, result.stdout, result.stderr)

        for standalone in (False, True, False):
            options = ("--target", "SXR") if standalone else ()
            package("--unbytecode", *options)
            names = compiled_names(compiled)
            with zipfile.ZipFile(source) as archive:
                source_names = set(archive.namelist())
                assert archive.testzip() is None
            assert (discord_source in names) == (not standalone), names
            assert (discord_bytecode in names) == (not standalone), names
            assert (discord_source in source_names) == (not standalone), source_names
            assert "Scripts/Main.zsharp" in names and "Scenes/Main.zscene" in names, names
            assert "scratch.txt" not in names and "scratch.txt" not in source_names
            assert ".zattributes" not in names and ".zattributes" not in source_names

        embedded = root / "EmbeddedSXR.zgame"
        embedded_android = root / "EmbeddedAndroid.zgame"
        quest_only = "Scripts/QuestOnly.zsharp"
        write(quest_only, "zsharp = type.script\nnoticed room QuestOnly[] ()\n")
        write(".zattributes", rule.replace("(SXR)", "(SXR, Android)") +
              f"{quest_only} zsharp-exclude-build=(Android)\n")
        write(".zignore", "/scratch.txt\n/.zignore\n/.zattributes\n")
        write("C/Unused.zc.dll", "desktop module fixture\n")
        write("C/Unused.zc.sxr.so", "Quest module fixture\n")
        write(".ZSHARP-TARGETS/Reserved.txt", "target rows come only from the packager\n")
        package("--target", "universal", "--unbytecode")
        names = compiled_names(compiled, embedded, embedded_android)
        assert discord_source in names and discord_bytecode in names
        assert quest_only in names
        assert not any(name.startswith(".ZSHARP-TARGETS/") for name in names)
        quest_names = compiled_names(embedded)
        assert discord_source not in quest_names and discord_bytecode not in quest_names
        assert quest_only in quest_names
        phone_names = compiled_names(embedded_android)
        assert discord_source not in phone_names and discord_bytecode not in phone_names
        assert quest_only not in phone_names and ".zsharp-bytecode/modules/Scripts/QuestOnly.zsharp.zbc" not in phone_names
        extracted = root / "extracted universal source"
        with zipfile.ZipFile(source) as archive:
            assert archive.comment == b"ZSHARP-UNBYTECODED-1" and archive.testzip() is None
            source_names = set(archive.namelist())
            assert {".zignore", ".zattributes", discord_source, quest_only,
                    "C/Unused.zc.dll", "C/Unused.zc.sxr.so"} <= source_names
            assert "scratch.txt" not in source_names
            assert all(not name.lower().startswith(".zsharp-targets/") and not name.endswith(".zbc")
                       for name in source_names)
            archive.extractall(extracted)
        package("--target", "universal", folder=extracted)
        rebuilt_quest = root / "RebuiltSXR.zgame"
        rebuilt_android = root / "RebuiltAndroid.zgame"
        assert compiled_names(extracted / "Packages/Build.zgame", rebuilt_quest, rebuilt_android) == names
        assert compiled_names(rebuilt_quest) == quest_names
        assert compiled_names(rebuilt_android) == phone_names
        standalone_path = root / "DirectSXR.zgame"
        package("--target", "SXR")
        standalone_path.write_bytes(compiled.read_bytes())
        assert embedded.read_bytes() == standalone_path.read_bytes()
        package("--target", "Android")
        assert embedded_android.read_bytes() == compiled.read_bytes()
        write("Python/Helper.py", "def check():\n    return 42\n")
        write("Scripts/PythonOnly.zsharp", """zsharp = type.script
noticed room PythonOnly[] (
 import py:build_attributes_test.Python.Helper():
 noticed brain Start[] (
  number value = Function.call(py:Python.Helper:check []):
 )
)
""")
        package("--target", "Android", error="foreign-language feature unavailable in this player")
        assert embedded_android.read_bytes() == compiled.read_bytes()
        (project / "Scripts/PythonOnly.zsharp").unlink()
        write("project.zsettings", SETTINGS.replace(" XR: true:\n", " XR: false:\n"))
        package("--target", "universal")
        assert ".zsharp-targets/SXR.zgame" not in compiled_names(compiled, android=embedded_android)
        write("project.zsettings", SETTINGS.replace(" Android: true:\n", " Android: false:\n"))
        package("--target", "universal")
        assert ".zsharp-targets/Android.zgame" not in compiled_names(compiled, embedded)
        package("--target", "Android", error="require Android: true")
        write("project.zsettings", SETTINGS)
        write(".zattributes", rule)

        write(discord_source, "invalid source deliberately excluded from this target\n")
        package("--target", "SXR")
        package(error="Scripts/Discord.zsharp")
        package("--target", "UNKNOWN", error="UNKNOWN")
        write(discord_source, HELPER)

        dependency = "zattributes_tests_disallowed_dependency"
        write("project.zsettings", SETTINGS.replace(
            " zsharpgame:1.0.0.2\n", f" zsharpgame:1.0.0.2\n {dependency}:1.0.0.0\n",
        ))
        write(".zattributes", rule + f"Dependencies/{dependency}/ zsharp-exclude-build=(SXR)\n")
        package("--target", "SXR")
        assert not (project / "Dependencies" / dependency).exists()
        write(f"Dependencies/{dependency}/unexpected.txt", "would be packaged if traversal ignored attributes\n")
        package("--target", "SXR", "--unbytecode")
        assert all(not name.startswith(f"Dependencies/{dependency}/") for name in compiled_names(compiled))
        with zipfile.ZipFile(source) as archive:
            assert all(not name.startswith(f"Dependencies/{dependency}/") for name in archive.namelist())
        write("project.zsettings", SETTINGS)

        # The filtered-out homonym must not make the retained import ambiguous.
        write("Scripts/Main.zsharp", """zsharp = type.script
noticed room Main[] (
 import build_attributes_test.Shared():
 noticed brain Start[] (
  Function.call(Shared:Shared:Check):
 )
)
""")
        write("Scripts/Shared.zsharp", HELPER)
        write("Drafts/Shared.zsharp", HELPER)
        write(".zattributes", rule + "Drafts/Shared.zsharp zsharp-exclude-build=(SXR)\n")
        package("--target", "SXR")
        package(error="ambiguous")
        (project / "Scripts/Shared.zsharp").unlink()
        package("--target", "SXR", error="excluded")
        write("Scripts/Main.zsharp", "zsharp = type.script\nnoticed room Main[] ()\n")

        write("Scripts/Attached.zsharp", ATTACHMENT)
        write("Objects/Box.zobject", "zsharp = type.object\nnoticed object Box[] (shape: cube:)\n")
        placements = [{"id": "Box", "name": "Box", "location": {"x": 0, "y": 0, "z": 0},
                       "scripts": {"script": "Attached.zsharp", "attr": {"description": "attached fixture"}}}]
        write("Scenes/Main.zscene", SCENE.format(placements=json.dumps(placements)))
        write(".zattributes", rule + "Scripts/Attached.zsharp zsharp-exclude-build=(SXR)\n")
        package()
        package("--target", "SXR", error="Attached.zsharp")
        write(".zattributes", rule + "Scenes/Main.zscene zsharp-exclude-build=(SXR)\n")
        package("--target", "SXR", error="Scenes/Main.zscene")

        write(".zattributes", "Scripts/Discord.zsharp zsharp-exclude-build=(SXR\n")
        package("--target", "SXR", error=".zattributes")
    print("PASS: target-specific build attributes for source, bytecode, dependencies and required files")


if __name__ == "__main__":
    main()
