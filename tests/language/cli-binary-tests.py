"""Check native CLI binary ranges, append, exclusive writes and replacement."""
import argparse
import hashlib
import os
from pathlib import Path
import stat
import subprocess
import tempfile
import zlib


def program(body, imported=True):
    return f"""zsharp = type.script
noticed room Main[] (
    {"import ZSharp.CLI():" if imported else ""}
    noticed brain Start[] (
        {body}
    )
)
"""


def check(binary, root):
    env = {k: v for k, v in os.environ.items() if not k.startswith("ZSHARP_")}
    env.update(ZSHARP_SKIP_UPDATE_CHECK="1", ZSHARP_SKIP_DESKTOP_INTEGRATION="1",
               ZSHARP_SKIP_ASSOCIATION_INSTALL="1", HOME=str(root), LOCALAPPDATA=str(root),
               XDG_CONFIG_HOME=str(root), XDG_DATA_HOME=str(root), XDG_STATE_HOME=str(root))
    project = root / "project"
    project.mkdir()
    (project / "project.zsettings").write_text("""zsharp = type.settings
Project: "Binary CLI":
PID: "binary_cli_test":
Version: [1.0.0.0]:
Authors: ["Tests"]:
Description: "Native filesystem regression":
ZSharp: [2.0.0.0]:
Dependencies ():
""", encoding="utf-8")

    def run(*args, cwd=project, error=None):
        result = subprocess.run([binary, *args], cwd=cwd, env=env, capture_output=True,
                                encoding="utf-8", errors="replace", timeout=45)
        if error:
            assert result.returncode > 0 and error in result.stdout + result.stderr, result
        else:
            assert result.returncode == 0, result
        return result.stdout.splitlines()

    source = project / "Main.zsharp"
    bytecode = project / "Main.zbc"
    source.write_text(program('Print(FS.readHex("x", 0, 1)):', imported=False), encoding="utf-8")
    run("compile", source, "-o", bytecode, error="ZSharp.CLI")
    source.write_text(program('Print(FS.readHex("x", 0)):'), encoding="utf-8")
    run("compile", source, "-o", bytecode, error="FS.readHex")

    # Each rejected operation must raise a catchable error before modifying data.
    failures = [
        'FS.writeNewHex("existing", "31"):',
        'FS.writeNewHex("odd", "123"):',
        'FS.replaceHex("existing", "abx1"):',
        'FS.appendHex("existing", "ff 0"):',
        'FS.appendHex("missing", "ff"):',
        'FS.replaceText("folder", "x"):',
        'FS.replaceHex("missing/child", "00"):',
        'Print(FS.readHex("missing", 0, 1)):',
        'Print(FS.readHex("folder", 0, 1)):',
        'Print(FS.readHex("existing", -1, 1)):',
        'Print(FS.readHex("existing", 0, 1.5)):',
        'Print(FS.readHex("existing", "0", 1)):',
        'Print(FS.readHex("existing", 0, 16777217)):',
        'Print(FS.readHex("existing", 9223372036854775807, 1)):',
        'Print(FS.readText("copy.bin")):',
        'Print(FS.sha256("missing")):',
        'Print(FS.crc32("folder")):',
    ]
    if os.name == "nt":
        failures += [
            'FS.writeNewHex("existing:stream", "ff"):',
            'FS.replaceText("existing:stream", "bad"):',
            'FS.appendHex("existing:stream", "ff"):',
            'Print(FS.readHex("existing:stream", 0, 1)):',
        ]
    try:
        (root / "probe").symlink_to("missing")
    except OSError:
        if os.name != "nt":
            raise
        links = False
    else:
        links = True
        failures += [
            'FS.writeNewHex("link", "00"):',
            'FS.appendHex("link", "00"):',
            'FS.replaceHex("link", "00"):',
            'FS.replaceText("link", "bad"):',
            'Print(FS.readHex("link", 0, 1)):',
            'Print(FS.sha256("link")):',
            'Print(FS.crc32("link")):',
            'FS.replaceText("dangling", "bad"):',
        ]
    body = """
        FS.writeNewHex("雪.bin", "00aBff0D0a"):
        FS.appendHex("雪.bin", "8000"):
        Print(FS.readHex("雪.bin", 0, 99)):
        Print(FS.readHex("雪.bin", 1, 2)):
        Print(FS.readHex("雪.bin", 2, 0) == ""):
        Print(FS.readHex("雪.bin", 7, 1) == ""):
        Print(FS.readHex("雪.bin", 4096, 5) == ""):
        Print(FS.readHex("雪.bin", 4294967296, 5) == ""):
        FS.replaceHex("copy.bin", FS.readHex("seed.bin", 0, 65536)):
        FS.replaceText("report", "café"):
        FS.replaceText("fresh", "first"):
        FS.replaceHex("empty", ""):
        FS.writeNewHex("blank", ""):
        FS.appendHex("existing", ""):
        Print(FS.sha256("copy.bin")):
        Print(FS.crc32("copy.bin")):
        Print(FS.sha256("blank")):
        Print(FS.crc32("empty")):
        Print(FS.sha256("雪.bin")):
        Print(FS.crc32("雪.bin")):
        Print(FS.readHex("large", 16777216, 8)):
        Print(FS.sha256("large")):
        Print(FS.crc32("large")):
    """
    for i, statement in enumerate(failures):
        body += f'\n        try ({statement}) catch[Failure{i}] (Print("caught{i}"):)\n'
    source.write_text(program(body), encoding="utf-8")
    run("compile", source, "-o", bytecode)
    seed = bytes(range(256)) * 67 + bytes(1)
    checksums = []
    for data in (seed, b"", bytes.fromhex("00abff0d0a8000")):
        checksums += [hashlib.sha256(data).hexdigest(), f"{zlib.crc32(data):08x}"]
    # A file can exceed the per-operation size limit. Seeking to its tail and
    # computing both complete digests must not depend on FS.readText.
    chunk = bytes(range(256)) * 4096
    tail = b"\x00\xff"
    digest = hashlib.sha256()
    crc = 0
    for data in [chunk] * 16 + [tail]:
        digest.update(data)
        crc = zlib.crc32(data, crc)
    checksums += [tail.hex(), digest.hexdigest(), f"{crc:08x}"]
    for mode, path in (("run", source), ("run-bytecode", bytecode)):
        caller = root / (mode + " caller")
        caller.mkdir()
        (caller / "folder").mkdir()
        (caller / "seed.bin").write_bytes(seed)
        with (caller / "large").open("wb") as stream:
            for _ in range(16):
                stream.write(chunk)
            stream.write(tail)
        (caller / "existing").write_bytes(b"preserve")
        (caller / "empty").write_bytes(b"replace me")
        (caller / "report").write_bytes(b"old")
        if os.name != "nt":
            (caller / "report").chmod(0o640)
            (caller / "previous").hardlink_to(caller / "report")
        if links:
            (caller / "link").symlink_to("existing")
            (caller / "dangling").symlink_to("missing")
        output = run(mode, path, cwd=caller)
        assert output == ["00abff0d0a8000", "abff", "alive", "alive", "alive", "alive",
                          *checksums, *(f"caught{i}" for i in range(len(failures)))], (mode, output)
        assert (caller / "copy.bin").read_bytes() == seed
        assert (caller / "report").read_bytes() == "café".encode()
        assert (caller / "fresh").read_bytes() == b"first"
        assert (caller / "existing").read_bytes() == b"preserve"
        assert (caller / "empty").read_bytes() == (caller / "blank").read_bytes() == b""
        assert not (caller / "odd").exists() and not (caller / "missing").exists()
        assert not list(caller.glob(".zsharp-*.tmp"))
        if os.name != "nt":
            assert (caller / "previous").read_bytes() == b"old"
            assert stat.S_IMODE((caller / "report").stat().st_mode) == 0o640
        if links:
            assert (caller / "link").is_symlink() and (caller / "dangling").is_symlink()
    print(f"PASS native binary CLI source and bytecode, {len(failures)} error cases per mode, links={links}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    options = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="zsharp binary cli ") as folder:
        check(options.binary.resolve(strict=True), Path(folder))
