"""Exercise game-defined .zsmod inputs through packaging and explicit mod execution."""

import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile


GAME_ID = "gamesproject"
TITLE = "Test Mod"
DESCRIPTION = "This is a test mod!"
VERSION = "1.0"
DETAILS_LINE = f"Details {TITLE} | {DESCRIPTION} | {VERSION}"
SOURCE_ROOT = Path(__file__).resolve().parents[2]

DEFINITION = """\
zsharp = type.script:mod

noticed room[Mod] ModDetails[] (
    import ZSharp.Mod():

    noticed brain Details[text Title, text Description, text Version] (
        if[Title == "" or Description == "" or Version == ""] (
            Print("A mod detail is empty", error):
        ) else (
            Print("Details " + Title + " | " + Description + " | " + Version):
        )
    )
)
"""

CREDITS_DEFINITION = """\
zsharp = type.script:mod

noticed room[Mod] ModCredits[] (
    import ZSharp.Mod():

    noticed brain Credits[text Author] (
        Print("Credits " + Author):
    )
)
"""

CREDITS_FEED = """\
zsharp = type.script

noticed room[Mod] Credits[] (
    import gamesproject.ModCredits():

    noticed brain Credits[] (
        Mod.feed("Mod Author"):
    )
)
"""

MOD_IMPORT = "import gamesproject.ModDetails():"
FEED = 'Mod.feed ("Test Mod", "This is a test mod!", "1.0"):'
GROUPED_FEED = (
    'Mod.feed(["Scripts/One.zsharp","Scripts/Two.zsharp","Scripts/Unused.zsharp"],\n'
    '            ["Scripts/Two.zsharp","Version":"1.0","Description":"This is a test mod!"],\n'
    '            ["Scripts/One.zsharp","title":"Test Mod"]):'
)
HELPER_MODULE = """\
zsharp = type.script
noticed room Helper[] (
    noticed brain Start[] (
        Print("Companion ran"):
    )
)
"""


def mod_module(import_line=MOD_IMPORT, body=FEED):
    return f"""\
zsharp = type.script

noticed room[Mod] Details[] (
    {import_line}

    noticed brain Details[] (
        {body}
    )
)
"""


def make_project(directory, pid):
    directory.mkdir()
    (directory / "project.zsettings").write_text(
        f"""\
zsharp = type.settings
Project: "{pid}":
PID: "{pid}":
Version: [1.0.0.0]:
Authors: ["Z# Tests"]:
Description: "Mod definition test fixture":
ZSharp: [2.0.0.0]:
Dependencies (
):
""",
        encoding="utf-8",
    )


def exercise(executable, root):
    profile = root / "profile"
    profile.mkdir()
    addons = root / "addons"
    env = {key: value for key, value in os.environ.items() if not key.startswith("ZSHARP_")}
    env.update({
        "HOME": str(profile),
        "LOCALAPPDATA": str(profile),
        "XDG_CONFIG_HOME": str(profile),
        "XDG_DATA_HOME": str(profile),
        "ZSHARP_ADDON_HOME": str(addons),
        "ZSHARP_PACKAGE_CACHE": str(root / "cache"),
        "ZSHARP_PROJECT_REGISTRY": str(root / "project-registry"),
        "ZSHARP_PACKAGE_REGISTRY": str(root / "package-registry"),
        "ZSHARP_PLAY_STATS_REGISTRY": str(root / "play-stats"),
        "ZSHARP_SKIP_ASSOCIATION_INSTALL": "1",
        "ZSHARP_SKIP_DESKTOP_INTEGRATION": "1",
        "ZSHARP_SKIP_UPDATE_CHECK": "1",
        "ZSHARP_HUB_CONSOLE_ONLY": "1",
    })

    def run(*args, succeeds=True):
        result = subprocess.run(
            [str(executable), *map(str, args)], cwd=root, env=env,
            capture_output=True, text=True, timeout=30,
        )
        assert 0 <= result.returncode < 128, (args, "native process crashed", result)
        if succeeds is not None:
            assert (result.returncode == 0) == succeeds, (args, result.stdout, result.stderr)
        return result

    def create_mod(pid, body=FEED, import_line=MOD_IMPORT, target=GAME_ID, companions=()):
        source = root / pid
        make_project(source, pid)
        (source / "game-addon.txt").write_text(target + "\n", encoding="utf-8")
        (source / "Details.zsharp").write_text(mod_module(import_line, body), encoding="utf-8")
        for relative in companions:
            companion = source / relative
            companion.parent.mkdir(parents=True, exist_ok=True)
            companion.write_text(HELPER_MODULE, encoding="utf-8")
        result = run("package", "mod", source, "TestMod", succeeds=None)
        archive = source / "Packages" / "TestMod.zmod"
        return result, archive

    game = root / "game"
    make_project(game, GAME_ID)
    definition = game / "ModDetails.zsmod"
    definition.write_text(DEFINITION, encoding="utf-8")
    run("check", definition)
    definition_bytecode = game / "ModDetails.zbc"
    run("compile", definition, "-o", definition_bytecode)
    run("check-bytecode", definition_bytecode)
    launcher = game / "Main.zsharp"

    def write_launcher(pid=None, module="Details.zsharp", path=launcher):
        command = f'Mod.run("{pid}", "{module}"):' if pid is not None else ""
        path.write_text(
            f"""\
zsharp = type.script
noticed room Main[] (
    import ZSharp.Mod():
    noticed brain Start[] (
        {command}
        Print("Game continued"):
    )
)
""",
            encoding="utf-8",
        )

    write_launcher()
    run("check", launcher)
    assert run("run", launcher).stdout.splitlines() == ["Game continued"]

    pid = "test_mod"
    built, archive = create_mod(pid)
    assert built.returncode == 0, (built.stdout, built.stderr)
    assert archive.is_file()
    assert b"Details.zsharp.zbc" in archive.read_bytes(), "Mod module did not compile"
    assert DETAILS_LINE not in run("addon", "install", archive).stdout
    assert run("run", launcher).stdout.splitlines() == ["Game continued"]

    write_launcher(pid)
    assert run("run", launcher).stdout.splitlines() == [DETAILS_LINE, "Game continued"]
    compiled = game / "Main.zbc"
    run("compile", launcher, "-o", compiled)
    assert run("run-bytecode", compiled).stdout.splitlines() == [DETAILS_LINE, "Game continued"]

    # Each feed declares its own game API. Ordinary and marked helper rooms
    # without a feed need no game-definition import.
    (game / "ModCredits.zsmod").write_text(CREDITS_DEFINITION, encoding="utf-8")
    many_mod = root / "many_scripts"
    make_project(many_mod, "many_scripts")
    (many_mod / "game-addon.txt").write_text(GAME_ID + "\n", encoding="utf-8")
    scripts = {
        "Details.zsharp": mod_module(),
        "Credits.zsharp": CREDITS_FEED,
        "Helpers.zsharp": """\
zsharp = type.script
noticed room Helpers[] (
    noticed brain Start[] (
        Print("Helper ran"):
    )
)
""",
        "MarkedHelper.zsharp": """\
zsharp = type.script
noticed room[Mod] MarkedHelper[] (
    noticed brain Helper[] (
        Print("Marked helper ran"):
    )
)
""",
    }
    for filename, contents in scripts.items():
        (many_mod / filename).write_text(contents, encoding="utf-8")
    run("package", "mod", many_mod, "ManyScripts")
    many_archive = many_mod / "Packages" / "ManyScripts.zmod"
    entries = many_archive.read_bytes()
    for filename in scripts:
        assert f".zsharp-bytecode/modules/{filename}.zbc".encode() in entries
    run("addon", "install", many_archive)

    for module, output in (("Details.zsharp", DETAILS_LINE), ("Credits.zsharp", "Credits Mod Author")):
        write_launcher("many_scripts", module)
        assert run("run", launcher).stdout.splitlines() == [output, "Game continued"]

    for module in ("Helpers.zsharp", "MarkedHelper.zsharp"):
        write_launcher("many_scripts", module)
        result = run("run", launcher, succeeds=False)
        assert "Helper ran" not in result.stdout and "Marked helper ran" not in result.stdout

    # Details.zsharp's valid import must not carry over to Credits.zsharp.
    missing_import = CREDITS_FEED.replace("    import gamesproject.ModCredits():\n", "")
    (many_mod / "Credits.zsharp").write_text(missing_import, encoding="utf-8")
    run("package", "mod", many_mod, "MissingImport", succeeds=False)

    # Fields are matched by name across groups. Companion scripts are inert.
    companions = ("Scripts/One.zsharp", "Scripts/Two.zsharp", "Scripts/Unused.zsharp")
    built, grouped = create_mod("grouped_mod", body=GROUPED_FEED, companions=companions)
    assert built.returncode == 0, (built.stdout, built.stderr)
    grouped_archive = grouped.read_bytes()
    assert all(path.encode() in grouped_archive for path in companions)
    grouped_source = root / "grouped_mod" / "Details.zsharp"
    grouped_bc = grouped_source.with_suffix(".zbc")
    run("compile", grouped_source, "-o", grouped_bc)
    run("check-bytecode", grouped_bc)
    assert DETAILS_LINE not in run("addon", "install", grouped).stdout
    write_launcher("grouped_mod")
    assert run("run", launcher).stdout.splitlines() == [DETAILS_LINE, "Game continued"]

    # A signed numeric literal and a status literal reach their typed parameters.
    (game / "ModValues.zsmod").write_text("""\
zsharp = type.script:mod
noticed room[Mod] ModValues[] (
    import ZSharp.Mod():
    noticed brain Details[number Amount, status Ready] (
        if[Amount == -1.25 and Ready == alive] (
            Print("Typed values accepted"):
        )
    )
)
""", encoding="utf-8")
    typed_feed = 'Mod.feed(["Details.zsharp"], ["Details.zsharp","Ready":alive,"Amount":-1.25]):'
    built, typed = create_mod("typed_groups", body=typed_feed,
                              import_line="import gamesproject.ModValues():")
    assert built.returncode == 0, (built.stdout, built.stderr)
    run("addon", "install", typed)
    write_launcher("typed_groups")
    assert run("run", launcher).stdout.splitlines() == ["Typed values accepted", "Game continued"]

    no_values = """\
zsharp = type.script:mod
noticed room[Mod] ModNoValues[] (
    import ZSharp.Mod():
    noticed brain Details[] (
        Print("No fields needed"):
    )
)
"""
    (game / "ModNoValues.zsmod").write_text(no_values, encoding="utf-8")
    built, no_fields = create_mod("no_field_groups", body='Mod.feed(["Details.zsharp"]):',
                                  import_line="import gamesproject.ModNoValues():")
    assert built.returncode == 0, (built.stdout, built.stderr)
    run("addon", "install", no_fields)
    write_launcher("no_field_groups")
    assert run("run", launcher).stdout.splitlines() == ["No fields needed", "Game continued"]

    invalid_packages = (
        ("undeclared_group", GROUPED_FEED.replace(
            '["Scripts/One.zsharp","title"', '["Details.zsharp","title"'), "is not declared"),
        ("duplicate_field", GROUPED_FEED.replace(
            '"Version":"1.0"', '"Title":"Duplicate","Version":"1.0"'), "duplicate Mod.feed field"),
        ("duplicate_group", GROUPED_FEED.replace(
            '["Scripts/Two.zsharp","Version"', '["Scripts/One.zsharp","Version"'),
         "duplicate Mod.feed group"),
        ("missing_companion", GROUPED_FEED.replace("Scripts/One.zsharp", "Scripts/Missing.zsharp"),
         "is unavailable in the mod package"),
        ("external_companion", GROUPED_FEED.replace("Scripts/One.zsharp", "../One.zsharp"),
         "must be a project-relative .zsharp path"),
    )
    for invalid_id, body, diagnostic in invalid_packages:
        built, _ = create_mod(invalid_id, body=body, companions=companions)
        assert built.returncode != 0 and diagnostic in built.stderr, (
            invalid_id, built.stdout, built.stderr)

    invalid_fields = (
        ("unknown_field", GROUPED_FEED.replace('"title":', '"Unknown":'),
         "unknown Mod.feed field 'Unknown'"),
        ("missing_field", GROUPED_FEED.replace(',"Description":"This is a test mod!"', ""),
         "missing Mod.feed field 'Description'"),
        ("wrong_field_type", GROUPED_FEED.replace('"Version":"1.0"', '"Version":1.0'),
         "value for 'Version' does not match"),
    )
    for invalid_id, body, diagnostic in invalid_fields:
        built, bad_archive = create_mod(invalid_id, body=body, companions=companions)
        assert built.returncode == 0, (invalid_id, built.stdout, built.stderr)
        run("addon", "install", bad_archive)
        write_launcher(invalid_id)
        rejected = run("run", launcher, succeeds=False)
        assert diagnostic in rejected.stderr and not rejected.stdout.strip(), (
            invalid_id, rejected.stdout, rejected.stderr)
    write_launcher(pid)

    # An actual game package carries both the developer definition and its bytecode.
    game_package = root / "packaged-game"
    shutil.copytree(SOURCE_ROOT / "tests/fixtures/game_instances", game_package)
    package_settings = game_package / "project.zsettings"
    settings = package_settings.read_text(encoding="utf-8")
    package_settings.write_text(
        settings.replace("[1.4.0.0]", "[2.0.0.0]"),
        encoding="utf-8",
    )
    packages = game_package / "Packages"
    guide = game_package / "MODDING.md"
    run("package", "game", game_package, "BaseGame", "--unbytecode")
    assert not guide.exists()
    assert b"MODDING.md" not in (packages / "BaseGame.zgame").read_bytes()
    with zipfile.ZipFile(packages / "BaseGame-unbytecoded.zgame") as source_archive:
        assert "MODDING.md" not in source_archive.namelist()

    handwritten = b"# Modding tips\n\nKeep community submissions family-friendly.\n"
    guide.write_bytes(handwritten)
    details_path = game_package / "ModDetails.zsmod"
    details_path.write_text(DEFINITION, encoding="utf-8")
    credits_path = game_package / "ModCredits.zsmod"
    credits_path.write_text(CREDITS_DEFINITION, encoding="utf-8")
    run("package", "game", game_package, "ModGame", "--unbytecode")
    compiled_game = packages / "ModGame.zgame"
    packaged = compiled_game.read_bytes()
    assert b".zsharp-bytecode/modules/ModDetails.zsmod.zbc" in packaged
    assert b"zsharp = type.script:mod" in packaged
    generated = guide.read_bytes()
    assert handwritten in generated
    assert b"MODDING.md" in packaged and generated in packaged
    with zipfile.ZipFile(packages / "ModGame-unbytecoded.zgame") as source_archive:
        assert source_archive.read("MODDING.md") == generated
    markdown = generated.decode("utf-8")
    for term in ("scene_instance_tests.ModDetails", "scene_instance_tests.ModCredits",
                 "Title", "Description", "Version", "Author", "text", '"Title":'):
        assert term in markdown, markdown
    assert "Mod.feed([" in "".join(markdown.split()), markdown

    snippets = re.findall(r"^```[^\n]*\n(zsharp = type\.script\n.*?)^```", markdown, re.M | re.S)
    assert len(snippets) == 2, markdown
    example_game = root / "example-game"
    make_project(example_game, "scene_instance_tests")
    for path in game_package.glob("*.zsmod"):
        shutil.copyfile(path, example_game / path.name)
    example_launcher = example_game / "Main.zsharp"
    example_results = []
    for index, example in enumerate(snippets):
        example_pid = f"guide_example_{index}"
        example_project = root / example_pid
        make_project(example_project, example_pid)
        (example_project / "game-addon.txt").write_text("scene_instance_tests\n", encoding="utf-8")
        (example_project / "Script.zsharp").write_text(example, encoding="utf-8")
        run("package", "mod", example_project, "GuideExample")
        run("addon", "install", example_project / "Packages" / "GuideExample.zmod")
        write_launcher(example_pid, "Script.zsharp", path=example_launcher)
        outputs = run("run", example_launcher).stdout.splitlines()
        assert len(outputs) == 2 and outputs[1] == "Game continued", outputs
        example_results.append(outputs[0].split()[0])
    assert set(example_results) == {"Details", "Credits"}, example_results

    compiled_mtime = compiled_game.stat().st_mtime_ns
    guide_mtime = guide.stat().st_mtime_ns
    run("package", "game", game_package, "ModGame", "--unbytecode")
    assert guide.read_bytes() == generated
    assert compiled_game.stat().st_mtime_ns == compiled_mtime and guide.stat().st_mtime_ns == guide_mtime
    footer = b"\n## Testing maps\n\nBegin in the practice scene.\n"
    guide.write_bytes(generated + footer)
    credits_path.write_text(CREDITS_DEFINITION.replace("Author", "Contributor"), encoding="utf-8")
    run("package", "game", game_package, "ModGame")
    refreshed = guide.read_bytes()
    assert handwritten in refreshed and refreshed.endswith(footer)
    assert b'"Contributor":' in refreshed and b'"Author":' not in refreshed
    (game_package / ".zignore").write_text("/ModCredits.zsmod\n", encoding="utf-8")
    run("package", "game", game_package, "FilteredModGame", "--unbytecode")
    with zipfile.ZipFile(packages / "FilteredModGame-unbytecoded.zgame") as source_archive:
        filtered = source_archive.read("MODDING.md")
        assert b".ModDetails" in filtered and b".ModCredits" not in filtered
    details_path.unlink()
    credits_path.unlink()
    run("package", "game", game_package, "RemovedModGame", "--unbytecode")
    cleaned = guide.read_bytes()
    assert cleaned.startswith(handwritten) and cleaned.endswith(footer)
    assert b"ZSHARP MODDING GUIDE" not in cleaned and b"ModDetails" not in cleaned
    with zipfile.ZipFile(packages / "RemovedModGame-unbytecoded.zgame") as source_archive:
        assert source_archive.read("MODDING.md") == cleaned

    # A generated-only guide disappears once all of its definitions are removed.
    guide.unlink()
    details_path.write_text(DEFINITION, encoding="utf-8")
    run("package", "game", game_package, "GeneratedGuide")
    assert guide.is_file()
    details_path.unlink()
    for _ in range(2):
        run("package", "game", game_package, "GeneratedGuide", "--unbytecode")
        assert not guide.exists()
        with zipfile.ZipFile(packages / "GeneratedGuide-unbytecoded.zgame") as source_archive:
            assert "MODDING.md" not in source_archive.namelist()

    run("addon", "remove", GAME_ID, "mod", pid)
    run("run", launcher, succeeds=False)
    manual = addons / GAME_ID / "mods" / "Test Mod (manual).zmod"
    manual.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(archive, manual)
    assert run("run", launcher).stdout.splitlines() == [DETAILS_LINE, "Game continued"]
    write_launcher(pid, "../Details.zsharp")
    run("run", launcher, succeeds=False)

    built, empty = create_mod("empty_title", body='Mod.feed ("", "description", "1.0"):')
    assert built.returncode == 0, (built.stdout, built.stderr)
    run("addon", "install", empty)
    write_launcher("empty_title")
    rejected = run("run", launcher, succeeds=False)
    assert "A mod detail is empty" in rejected.stderr
    assert "Game continued" not in rejected.stdout
    launcher.write_text(
        launcher.read_text(encoding="utf-8").replace(
            'Mod.run("empty_title", "Details.zsharp"):',
            'try (\n'
            '            Mod.run("empty_title", "Details.zsharp"):\n'
            '        ) catch[Reason] (\n'
            '            Print("Caught " + Reason):\n'
            '        )',
        ),
        encoding="utf-8",
    )
    caught = run("run", launcher).stdout.splitlines()
    assert caught[0] == "Caught A mod detail is empty" and caught[-1] == "Game continued", caught

    invalid = [
        ("missing_import", FEED, ""),
        ("foreign_import", FEED, "import othergame.ModDetails():"),
        ("missing_definition", FEED, "import gamesproject.UnknownDetails():"),
        ("wrong_count", 'Mod.feed ("Test Mod", "1.0"):', MOD_IMPORT),
        ("wrong_type", 'Mod.feed ("Test Mod", "test", 1):', MOD_IMPORT),
        ("second_feed", FEED + "\n        " + FEED, MOD_IMPORT),
        ("file_operation", 'File.write("unexpected.txt", "unexpected"):\n        ' + FEED, MOD_IMPORT),
    ]
    for invalid_id, body, import_line in invalid:
        built, bad_archive = create_mod(invalid_id, body=body, import_line=import_line)
        if built.returncode == 0:
            installed = run("addon", "install", bad_archive, succeeds=None)
            if installed.returncode == 0:
                write_launcher(invalid_id)
                result = run("run", launcher, succeeds=False)
                assert DETAILS_LINE not in result.stdout
        assert not list(root.rglob("unexpected.txt"))

    built, other = create_mod("other_mod", target="othergame")
    if built.returncode == 0:
        run("addon", "install", other)
        misplaced = addons / GAME_ID / "mods" / other.name
        shutil.copyfile(other, misplaced)
    write_launcher("other_mod")
    run("run", launcher, succeeds=False)


if __name__ == "__main__":
    binary = Path(sys.argv[1]).resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="zsharp-mod-definitions-") as directory:
        exercise(binary, Path(directory))
    print("Compiled mod definitions, typed feeds and explicit execution passed")
