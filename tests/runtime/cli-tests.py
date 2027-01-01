"""Exercise native console scripts and named commands in an isolated profile."""

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile


COMMAND = "zsharp-cli-probe"
SETTINGS = f"""\
zsharp = type.settings
Project: "CLI probe":
PID: "cliprobe":
Version: [1.0.0.0]:
Authors: ["Tests"]:
Description: "Native console test":
ZSharp: [2.0.0.0]:
Dependencies ():
Console (
    Command: "{COMMAND}":
    Startup: "scripts/Entry.zsharp":
):
"""

ENTRY = """\
zsharp = type.script
noticed room Main[] (
    import ZSharp.CLI():
    import cliprobe.Helpers():

    noticed brain Start[] (
        text() Args = CLI.args():
        if[Args.Length > 0] (
            if[Args[0] == "stop"] (
                try (
                    number Result = Function.call(Entry:Main:Stop):
                    Print(Result):
                ) catch[Reason] (
                    Print("exit reached catch"):
                ) finally (
                    Print("outer cleanup"):
                )
                Print("execution continued"):
            ) else ()
        ) else ()
        Print(Args.Length):
        Print(CLI.cwd()):
        number I = 0:
        loop (
            if[I >= Args.Length] (loop.end:) else ()
            Print("arg=" + Args[I]):
            I = I + 1:
        )
        text Label = Function.call(Helpers:Assets:Label):
        Print(Label):
        CLI.exit(0):
        Print("after exit"):
    )

    number Stop[] (
        try (
            CLI.error("requested stop"):
            CLI.exit(37):
        ) finally (
            Print("inner cleanup"):
        )
        feed(99):
    )
)
"""

HELPERS = """\
zsharp = type.script
noticed room Assets[] (
    noticed text Label[] (
        text Content = File.read("cli/message.template"):
        feed(Content):
    )
)
"""

FILES = """\
zsharp = type.script
noticed room Files[] (
    import ZSharp.CLI():
    noticed brain Start[] (
        text() Args = CLI.args():
        text Root = CLI.cwd():
        text Src = Path.absolute("./temp/../src"):
        text Folder = Path.join(Src, "sub folder"):
        text Path = Path.join(Folder, Args[0]):
        Print(Path.name(Path)):
        Print(Path.relative(Root, Path)):
        Print(Path.parent(Path) == Folder):
        Print(Path.parent(Args[1]) == Args[1]):
        Print(Path.inside(Src, Src)):
        Print(Path.inside(Src, "src-old/item")):
        Print(Path.inside(Src, "src/../outside")):
        if[FS.exists(Path)] (throw("unexpected file"):) else ()
        FS.makeDirectories(Folder):
        FS.makeDirectories(Folder):
        if[not Path.inside(Src, Path)] (throw("missing descendant"):) else ()
        if[FS.isLink(Folder)] (throw("unexpected link"):) else ()
        FS.writeNew(Path, FS.readText("seed.txt")):
        Print(FS.exists(Path)):
        Print(FS.readText(Path)):
        try (
            FS.writeNew(Path, "changed"):
        ) catch[WriteError] (
            Print("no overwrite"):
        )
        try (
            Print(FS.readText("missing.txt")):
        ) catch[ReadError] (
            Print("missing"):
        )
        try (
            Print(FS.readText("invalid.txt")):
        ) catch[EncodingError] (
            Print("bad utf8"):
        )
        try (
            FS.makeDirectories(Path):
        ) catch[FolderError] (
            Print("file in way"):
        )
        if[Args.Length > 2] (
            Print(FS.isLink(Args[2])):
            Print(Path.inside(Src, Path.join(Args[2], "future.txt"))):
        ) else ()
    )
)
"""


def exercise(binary, root):
    project = root / "tool project"
    caller = root / "user project"
    profile = root / "profile"
    scripts = project / "scripts"
    commands = root / "command bin"
    for path in (scripts, caller, profile, commands, project / "cli"):
        path.mkdir(parents=True)
    env = {k: v for k, v in os.environ.items() if not k.startswith("ZSHARP_")}
    env.update(
        HOME=str(profile), LOCALAPPDATA=str(profile), XDG_DATA_HOME=str(profile),
        XDG_CONFIG_HOME=str(profile), ZSHARP_PACKAGE_CACHE=str(root / "cache"),
        ZSHARP_PROJECT_REGISTRY=str(root / "projects.json"),
        ZSHARP_PACKAGE_REGISTRY=str(root / "packages.json"),
        ZSHARP_PLAY_STATS_REGISTRY=str(root / "playtime.json"),
        ZSHARP_SKIP_DESKTOP_INTEGRATION="1", ZSHARP_SKIP_ASSOCIATION_INSTALL="1",
        ZSHARP_SKIP_UPDATE_CHECK="1", ZSHARP_HUB_CONSOLE_ONLY="1",
        ZSHARP_CLI_BIN=str(commands), PATH=str(commands) + os.pathsep + env["PATH"],
    )

    def run(*args, code=0):
        result = subprocess.run(
            list(map(str, args)), cwd=caller, env=env, stdin=subprocess.DEVNULL,
            capture_output=True, encoding="utf-8", timeout=30,
        )
        assert result.returncode == code, result
        return result

    def check_command(*prefix):
        args = ["--help", "--headless", "--provider", "a=b", "", "two words", 'a"b', "c:\\last\\",
                "χιονι 🐍", "--", "$HOME & %PATH%"]
        for values in ([], args):
            result = run(*prefix, *values)
            assert not result.stderr, result
            lines = result.stdout.splitlines()
            assert len(lines) >= 2 and lines[0] == str(len(values)), result
            assert Path(lines[1]).is_absolute() and Path(lines[1]).samefile(caller), result
            assert lines[2:] == ["arg=" + arg for arg in values] + ["bundled"], result
        result = run(*prefix, "stop", code=37)
        assert result.stdout.splitlines() == ["inner cleanup", "outer cleanup"], result
        assert result.stderr == "requested stop\n", result

    settings = project / "project.zsettings"
    entry = scripts / "Entry.zsharp"
    entry.write_text(ENTRY, encoding="utf-8")
    (project / "Helpers.zsharp").write_text(HELPERS, encoding="utf-8")
    (project / "cli" / "message.template").write_text("bundled", encoding="utf-8")
    (caller / "cli").mkdir()
    (caller / "cli" / "message.template").write_text("wrong directory", encoding="utf-8")
    for bad in (
        SETTINGS.replace(COMMAND, "../bad"), SETTINGS.replace(COMMAND, "CON"),
        SETTINGS.replace(COMMAND, "two words"), SETTINGS.replace("scripts/", "../"),
        SETTINGS.replace("scripts/Entry", "missing"),
        SETTINGS + 'Window (Startup: "scripts/Entry.zsharp":):\n',
        SETTINGS + "AllowedDevices (Windows: true: Android: true:):\n",
        SETTINGS.replace("Startup:", 'Command: "other": Startup:'),
        SETTINGS.replace(f'Command: "{COMMAND}":', ""),
    ):
        settings.write_text(bad, encoding="utf-8")
        result = run(binary, "check", settings, code=1)
        assert "Console" in result.stderr, result
    settings.write_text(SETTINGS, encoding="utf-8")
    run(binary, "check", settings)
    probe = project / "Probe.zsharp"
    probe.write_text(ENTRY.replace("import ZSharp.CLI():", ""), encoding="utf-8")
    assert "ZSharp.CLI" in run(binary, "check", probe, code=1).stderr
    probe.write_text(ENTRY.replace("import ZSharp.CLI():",
                                   "import ZSharp.CLI():\n    import ZSharp.Browser():"),
                     encoding="utf-8")
    blocked = run(binary, "check", probe, code=1)
    assert "browser" in blocked.stderr.lower(), blocked
    check_command(binary, "run", entry, "--")
    no_args = run(binary, "run", entry)
    assert no_args.stdout.startswith("0\n"), no_args
    assert not list(profile.rglob("*.log")), "normal exits should not create crash reports"

    probe.write_text(FILES, encoding="utf-8")
    (caller / "seed.txt").write_text("café", encoding="utf-8-sig")
    (caller / "invalid.txt").write_bytes(b"\xff")
    (caller / "src").mkdir()
    args = ["雪.txt", caller.anchor]
    expected = ["雪.txt", "src/sub folder/雪.txt", "alive", "alive", "dead",
                "dead", "dead", "alive", "café", "no overwrite", "missing",
                "bad utf8", "file in way"]
    link = caller / "src" / "link"
    try:
        link.symlink_to(profile, target_is_directory=True)
    except OSError:
        if os.name != "nt":
            raise
    else:
        args.append(str(link))
        expected += ["alive", "dead"]
    result = run(binary, "run", probe, "--", *args)
    assert result.stdout.splitlines() == expected and not result.stderr, result
    created = caller / "src" / "sub folder" / args[0]
    assert created.read_bytes() == "café".encode()
    probe.unlink()

    # An unused entry must never run just because it sorts before scripts/Entry.
    (project / "Another.zsharp").write_text(
        'zsharp = type.script\nnoticed room Other[] (noticed brain Start[] (Print("wrong entry"):))\n',
        encoding="utf-8",
    )
    ignore = project / ".zignore"
    for path in ("scripts/Entry.zsharp", "Helpers.zsharp"):
        ignore.write_text(path + "\n", encoding="utf-8")
        run(binary, "package", "app", project, "Probe", code=1)
    ignore.unlink()
    run(binary, "package", "app", project, "Probe", "--unbytecode")
    packaged = project / "Packages" / "Probe.zapp"
    source = packaged.with_name("Probe-unbytecoded.zapp")
    with zipfile.ZipFile(source) as archive:
        assert archive.read("cli/message.template") == b"bundled"
        assert {"scripts/Entry.zsharp", "Helpers.zsharp"} <= set(archive.namelist())
    data = packaged.read_bytes()
    assert b".zsharp-bytecode/startup.zbc" in data
    assert b".zsharp-bytecode/modules/Helpers.zsharp.zbc" in data
    launcher = commands / (COMMAND + (".exe" if os.name == "nt" else ""))
    blocked = run(binary, "run", packaged, "--", "stop", code=2)
    assert "cli install" in blocked.stderr and COMMAND in blocked.stderr, blocked
    assert not launcher.exists()
    launcher.write_bytes(b"unrelated")
    run(binary, "cli", "install", packaged, code=1)
    assert launcher.read_bytes() == b"unrelated"
    launcher.unlink()
    for package in (packaged, source):
        run(binary, "cli", "install", package)
        run(binary, "cli", "install", package)
        other = source if package == packaged else packaged
        run(binary, "cli", "install", other, code=1)
        run(binary, "cli", "uninstall", other, code=1)
        # Windows CreateProcess searches the parent PATH, so resolve the
        # command explicitly using the same private PATH as the child.
        found = shutil.which(COMMAND, path=env["PATH"])
        assert found and Path(found).samefile(launcher), found
        moved = package.with_suffix(".moved")
        package.rename(moved)
        try:
            check_command(found)
        finally:
            moved.rename(package)
        original = launcher.read_bytes()
        launcher.write_bytes(b"externally replaced")
        run(binary, "cli", "uninstall", package, code=1)
        assert launcher.read_bytes() == b"externally replaced"
        launcher.write_bytes(original)
        run(binary, "cli", "uninstall", package)
        assert not os.path.lexists(launcher)
        assert package.is_file() and created.read_bytes() == "café".encode()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="zcli-") as temp:
        exercise(Path(sys.argv[1]).resolve(), Path(temp).resolve())
    print("Console source, arguments, exits, paths, files and installed commands passed.")
