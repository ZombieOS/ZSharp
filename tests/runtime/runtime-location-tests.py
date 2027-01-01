"""Check source locations in runtime traces and compiled source maps."""

import hashlib
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile


SETTINGS = """\
zsharp = type.settings
Project: "Runtime Locations":
PID: "runtime_locations":
Version: [1.0.0.0]:
Authors: ["Test"]:
Description: "Runtime source map test":
ZSharp: [2.0.0.0]:
Dependencies ():
"""

SOURCE = """\
zsharp = type.script
noticed room Main[] (
    import runtime_locations.Errors():
    noticed brain Start[] (
        try (
            Function.call(Errors:Checks:Fail):
        ) finally (
            Print("cleanup"):
        )
    )
)
"""

FAILURE = """\
zsharp = type.script
noticed room Checks[] (
    noticed brain Fail[] (
        throw(
            "deliberate failure"
        ):
    )
)
"""


def run(binary, root, *args, fail=False, profile=False):
    environment = dict(os.environ, HOME=str(root), LOCALAPPDATA=str(root),
                       XDG_DATA_HOME=str(root / ".local" / "share"),
                       ZSHARP_SKIP_UPDATE_CHECK="1")
    if profile:
        environment["ZSHARP_PACKAGE_PROFILE"] = "1"
    result = subprocess.run([binary, *args], cwd=root, env=environment,
                            capture_output=True, text=True, timeout=30)
    assert (result.returncode != 0) == fail, (args, result.stdout, result.stderr)
    return result


def hash_bytecode(data):
    project_size, = struct.unpack_from("<I", data, 8)
    offset = 12 + project_size + 32
    data[offset:offset + 32] = hashlib.sha256(data[:offset] + data[offset + 32:]).digest()
    return data


def extract_module(archive, relative):
    with archive.open("rb") as stream:
        assert stream.read(8) == b"ZSPKG1\r\n"
        stream.seek(24, os.SEEK_CUR)
        for _ in range(2):
            length, = struct.unpack("<I", stream.read(4))
            stream.seek(length, os.SEEK_CUR)
        count, = struct.unpack("<I", stream.read(4))
        for _ in range(count):
            length, = struct.unpack("<I", stream.read(4))
            name = stream.read(length).decode("utf-8")
            length, = struct.unpack("<Q", stream.read(8))
            stream.seek(32, os.SEEK_CUR)
            if name == relative:
                return stream.read(length)
            stream.seek(length, os.SEEK_CUR)
    raise AssertionError(f"Missing archive entry {relative}")


def verify_locations(result):
    assert result.stdout.strip() == "cleanup", result.stdout
    assert "runtime error: deliberate failure" in result.stderr, result.stderr
    assert "at Checks.Fail (Scripts/Errors.zsharp:4:9)" in result.stderr, result.stderr
    assert "at Main.Start (Main.zsharp:6:13)" in result.stderr, result.stderr
    assert "instruction" not in result.stderr, result.stderr


def main(binary, old_binary):
    with tempfile.TemporaryDirectory(prefix="zsharp-locations-") as temporary:
        root = Path(temporary)
        (root / "project.zsettings").write_text(SETTINGS, encoding="utf-8")
        entry = root / "Main.zsharp"
        entry.write_text(SOURCE, encoding="utf-8")
        (root / "Scripts").mkdir()
        (root / "Scripts" / "Errors.zsharp").write_text(FAILURE, encoding="utf-8")
        verify_locations(run(binary, root, "run", entry, fail=True))

        bytecode = root / "Locations.zbc"
        run(binary, root, "compile", entry, "-o", bytecode)
        verify_locations(run(binary, root, "run-bytecode", bytecode, fail=True))
        if old_binary is not None:
            run(old_binary, root, "check-bytecode", bytecode)
            old_result = run(old_binary, root, "run-bytecode", bytecode, fail=True)
            assert "deliberate failure" in old_result.stderr and "instruction" in old_result.stderr, old_result

        mapped = bytecode.read_bytes()
        trailer = mapped.rindex(b"ZSL1")
        assert (b"Main.zsharp" in mapped[trailer:] and str(root).encode() not in mapped[trailer:])
        bytecode.write_bytes(hash_bytecode(bytearray(mapped[:trailer])))
        legacy = run(binary, root, "run-bytecode", bytecode, fail=True)
        assert re.search(r"at Main\.Start \(Main, instruction \d+\)", legacy.stderr), legacy.stderr

        malformed = bytearray(mapped)
        # The first map record must address an existing instruction.
        path_size, = struct.unpack_from("<I", malformed, trailer + 4)
        first_record = trailer + 8 + path_size + 8
        struct.pack_into("<I", malformed, first_record, 2**32 - 1)
        bytecode.write_bytes(hash_bytecode(malformed))
        run(binary, root, "check-bytecode", bytecode, fail=True)

    with tempfile.TemporaryDirectory(prefix="zsharp-locations-cache-") as temporary:
        root = Path(temporary)
        sample = Path(__file__).resolve().parents[2] / "tests/fixtures/game_instances"
        for path in sample.iterdir():
            if path.is_file():
                shutil.copyfile(path, root / path.name)
        settings = (root / "project.zsettings").read_text(encoding="utf-8")
        (root / "project.zsettings").write_text(
            settings.replace("1.4.0.0", "2.0.0.0"), encoding="utf-8")
        source = root / "Main.zsharp"
        cached_body = ("zsharp = type.script\nnoticed room Main[] (\n"
                       " noticed brain Start[] (\n"
                       f"  // {'A' * 1200}\n"
                       '  throw("cached failure"):\n'
                       " )\n)\n")
        source.write_text(cached_body, encoding="utf-8")
        run(binary, root, "package", "game", root, "CacheLocations", profile=True)
        source.write_text("// moved down\n\n" + cached_body, encoding="utf-8")
        rebuilt = run(binary, root, "package", "game", root, "CacheLocations", profile=True)
        assert re.search(r"package function cache: hits=[1-9]", rebuilt.stderr), rebuilt.stderr
        archive = root / "Packages" / "CacheLocations.zgame"
        bytecode = root / "Cached.zbc"
        bytecode.write_bytes(extract_module(archive, ".zsharp-bytecode/modules/Main.zsharp.zbc"))
        result = run(binary, root, "run-bytecode", bytecode, fail=True)
        assert "at Main.Start (Main.zsharp:7:3)" in result.stderr, result.stderr
    print("Source, compiled, finally, legacy, malformed, and rebased cache locations passed.")


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else None)
