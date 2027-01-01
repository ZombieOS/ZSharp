"""Check FS.list without reading names from the developer's host profile."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile


SETTINGS = """\
zsharp = type.settings
Project: "CLI listing test":
PID: "clilisting":
Version: [1.0.0.0]:
Authors: ["Tests"]:
Description: "Native CLI filesystem listing":
ZSharp: [2.0.0.0]:
Dependencies ():
Console (
    Command: "zsharp-list-test":
    Startup: "List.zsharp":
):
"""


SCRIPT = """\
zsharp = type.script
noticed room Listing[] (
    import ZSharp.CLI():
    noticed brain Start[] (
        text() Args = CLI.args():
        try (
            text() Names = FS.list(Args[0]):
            text() Empty = FS.list("empty"):
            Print(Empty.Length):
            Print(Names.Length):
            number Index = 0:
            loop (
                if[Index >= Names.Length] (loop.end:) else ()
                Print(Names[Index]):
                Index = Index + 1:
            )
        ) catch[Reason] (
            Print("list error"):
        )
    )
)
"""


def exercise(binary, root):
    profile = root / "profile"
    profile.mkdir()
    caller = root / "caller 雪"
    caller.mkdir()
    env = {k: v for k, v in os.environ.items() if not k.startswith("ZSHARP_")}
    env.update(HOME=str(profile), LOCALAPPDATA=str(profile), XDG_DATA_HOME=str(profile),
               XDG_CONFIG_HOME=str(profile), ZSHARP_SKIP_DESKTOP_INTEGRATION="1",
               ZSHARP_SKIP_ASSOCIATION_INSTALL="1", ZSHARP_SKIP_UPDATE_CHECK="1",
               ZSHARP_HUB_CONSOLE_ONLY="1")
    project = root / "project"
    project.mkdir()
    (project / "project.zsettings").write_text(SETTINGS, encoding="utf-8")
    script = project / "List.zsharp"
    script.write_text(SCRIPT, encoding="utf-8")

    def check(path, expected=None):
        result = subprocess.run([binary, "run", script, "--", path], cwd=caller, env=env,
                                capture_output=True, encoding="utf-8", timeout=30)
        assert result.returncode == 0 and not result.stderr, result
        lines = ["list error"] if expected is None else ["0", str(len(expected)), *sorted(expected)]
        assert result.stdout.splitlines() == lines, (path, result.stdout, lines)

    (caller / "empty").mkdir()
    folder = caller / "records 雪"
    folder.mkdir()
    (caller / "file").touch()
    names = ["Zed", "A", "apple", "10", "2", ".hidden", "a b", "雪", "Δ", "🕹"]
    names += [f"sample-{i}" for i in range(80)]
    for name in reversed(names):
        (folder / name).touch()
    check(".", ["empty", "file", folder.name])
    check("empty", [])
    check(folder.name, names)
    check(folder.resolve(), names)
    check("file")
    check("absent")
    check("")

    target = root / "outside"
    (target / "child").mkdir(parents=True)
    (target / "child" / "private").touch()
    link = caller / "link"
    try:
        link.symlink_to(target, target_is_directory=True)
    except OSError:
        if os.name != "nt":
            raise
        # Junctions exercise reparse point handling without symlink privileges.
        import _winapi
        _winapi.CreateJunction(str(target), str(link))
    check(".", ["empty", "file", folder.name, "link"])
    check("link")
    check("link/child")
    if os.name != "nt":
        # A non-UTF-8 directory entry cannot become a Z# text value.
        invalid = os.fsencode(folder) + b"/invalid-\xff"
        with open(invalid, "wb"):
            pass
        check(folder.name)
        os.unlink(invalid)
        check(folder.name, names)
    print("PASS: FS.list preserves UTF-8 names, sorts deterministically and rejects link traversal")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="zsharp list ") as tmp:
        exercise(Path(sys.argv[1]).resolve(strict=True), Path(tmp).resolve())
