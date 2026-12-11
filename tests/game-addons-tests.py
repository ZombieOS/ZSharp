"""Exercise compiled add-on packaging and DLC detection through the public CLI."""

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile


ASSET = b"unique add-on integrity fixture: 954b0e8e"
ADDON_ID = "bonus_pack"
GAME_ID = "addon_test_game"
OTHER_GAME_ID = "another_test_game"
SCRIPT = f"""\
zsharp = type.script
noticed room Main[] (
    import ZSharp.DLC():
    noticed brain Start[] (
        Print(DLC.installed("{ADDON_ID}")):
        Print(DLC.installed("missing_pack")):
    )
)
"""
READ_SCRIPT = f"""\
zsharp = type.script
noticed room Main[] (
    import ZSharp.DLC():
    noticed brain Start[] (
        Print(DLC.readText("{ADDON_ID}", "Assets/content.txt")):
    )
)
"""


def create_project(root, pid):
    root.mkdir()
    (root / "project.zsettings").write_text(
        f"""\
zsharp = type.settings
Project: "{pid}":
PID: "{pid}":
Version: [1.0.0.0]:
Authors: ["Z# Tests"]:
Description: "Game add-on test fixture":
ZSharp: [2.0.0.0]:
Dependencies (
):
""",
        encoding="utf-8",
    )


def create_addon(project, target=GAME_ID):
    create_project(project, ADDON_ID)
    (project / "game-addon.txt").write_text(target + "\n", encoding="utf-8")
    (project / "Assets").mkdir()
    (project / "Assets" / "content.txt").write_bytes(ASSET)


def default_addon_paths(profile):
    if os.name == "nt":
        zsharp_data = profile / "ZombieOS" / "ZSharp"
    elif sys.platform == "darwin":
        zsharp_data = profile / "Library" / "Application Support" / "ZSharp"
    else:
        zsharp_data = profile / "zsharp"
    return zsharp_data / "GameData", zsharp_data / "addons"


def exercise(binary, root):
    env = {key: value for key, value in os.environ.items() if not key.startswith("ZSHARP_")}
    profile = root / "profile"
    profile.mkdir()
    env.update({
        "HOME": str(profile),
        "LOCALAPPDATA": str(profile),
        "XDG_DATA_HOME": str(profile),
        "XDG_CONFIG_HOME": str(profile),
        "ZSHARP_ADDON_HOME": str(root / "addons"),
        "ZSHARP_PACKAGE_CACHE": str(root / "cache"),
        "ZSHARP_PROJECT_REGISTRY": str(root / "project-registry.json"),
        "ZSHARP_PACKAGE_REGISTRY": str(root / "package-registry.json"),
        "ZSHARP_PLAY_STATS_REGISTRY": str(root / "playtime.json"),
        "ZSHARP_SKIP_DESKTOP_INTEGRATION": "1",
        "ZSHARP_SKIP_ASSOCIATION_INSTALL": "1",
        "ZSHARP_SKIP_UPDATE_CHECK": "1",
        "ZSHARP_HUB_CONSOLE_ONLY": "1",
    })

    def run(*args, succeeds=True, custom_env=None):
        result = subprocess.run(
            [str(binary), *map(str, args)], cwd=root,
            env=env if custom_env is None else custom_env,
            capture_output=True, text=True, timeout=30,
        )
        assert 0 <= result.returncode < 128, (args, "native process crashed", result)
        assert (result.returncode == 0) == succeeds, (args, result.stdout, result.stderr)
        return result.stdout

    def check_status(expected, mode="run", script=None, custom_env=None):
        script = script or game_probe
        output = run(mode, script, custom_env=custom_env)
        assert output.splitlines() == [expected, "dead"], output

    game = root / "game"
    other_game = root / "other-game"
    for project, pid in ((game, GAME_ID), (other_game, OTHER_GAME_ID)):
        create_project(project, pid)
        (project / "Main.zsharp").write_text(SCRIPT, encoding="utf-8")
    game_probe = game / "Main.zsharp"
    other_probe = other_game / "Main.zsharp"
    reader = game / "ReadDLC.zsharp"
    reader.write_text(READ_SCRIPT, encoding="utf-8")
    wrong_path = game / "ReadWrongPath.zsharp"
    wrong_path.write_text(READ_SCRIPT.replace('"Assets/content.txt"', '"../project.zsettings"'),
                          encoding="utf-8")
    run("check", game_probe)
    compiled = game / "Main.zbc"
    run("compile", game_probe, "-o", compiled)
    check_status("dead")
    run("run", reader, succeeds=False)

    mod_project = root / "mod"
    create_addon(mod_project)
    run("package", "mod", mod_project, "BonusMod")
    mod = mod_project / "Packages" / "BonusMod.zmod"
    assert mod.is_file(), mod
    run("run", mod, succeeds=False)
    run("open", mod, succeeds=False)
    run("addon", "install", mod)
    override = root / "addons" / GAME_ID
    installed_mod = override / "mods" / f"{ADDON_ID}.zmod"
    assert installed_mod.read_bytes() == mod.read_bytes()
    old_mod = override / "mod" / installed_mod.name
    old_mod.parent.mkdir()
    installed_mod.rename(old_mod)
    listed = run("addon", "list", GAME_ID).splitlines()
    assert f"mod {ADDON_ID} 1.0.0.0" in listed, listed
    old_mod.rename(installed_mod)
    check_status("dead")

    dlc_project = root / "dlc"
    create_addon(dlc_project)
    (dlc_project / "Bonus.zsharp").write_text(
        """\
zsharp = type.script
noticed room Bonus[] (
    noticed brain Start[] (
        Print("DLC entry must not run automatically"):
    )
)
""",
        encoding="utf-8",
    )
    run("package", "dlc", dlc_project, "BonusDLC")
    dlc = dlc_project / "Packages" / "BonusDLC.zdlc"
    assert dlc.is_file(), dlc
    run("run", dlc, succeeds=False)
    run("open", dlc, succeeds=False)
    run("uninstall", dlc, succeeds=False)
    assert dlc.is_file()
    info = run("addon", "inspect", dlc)
    assert all(term in info for term in ("dlc", GAME_ID, ADDON_ID, "1.0.0.0")), info
    contents = dlc.read_bytes()
    assert contents.count(ASSET) == 1, "package must contain the test asset exactly once"
    assert b"Bonus.zsharp.zbc" in contents, "DLC script did not compile"
    corrupt = root / "Corrupt.zdlc"
    corrupt.write_bytes(contents.replace(ASSET, b"X" + ASSET[1:], 1))
    run("addon", "install", corrupt, succeeds=False)
    check_status("dead")

    mislabeled = root / "Mislabeled.zdlc"
    shutil.copyfile(mod, mislabeled)
    run("addon", "install", mislabeled, succeeds=False)
    check_status("dead")
    source_zip = root / "SourceZip.zdlc"
    with zipfile.ZipFile(source_zip, "w") as archive:
        archive.write(dlc_project / "project.zsettings", "project.zsettings")
        archive.write(dlc_project / "game-addon.txt", "game-addon.txt")
    run("addon", "install", source_zip, succeeds=False)
    run("run", source_zip, succeeds=False)

    stdout = run("addon", "install", dlc)
    assert "DLC entry must not run automatically" not in stdout
    run("addon", "install", dlc)
    dlc.unlink()
    check_status("alive")
    run("addon", "install", corrupt, succeeds=False)
    check_status("alive")
    check_status("alive", "run-bytecode", compiled)
    assert run("run", reader).rstrip("\n") == ASSET.decode("ascii")
    run("run", wrong_path, succeeds=False)
    check_status("dead", script=other_probe)
    assert ADDON_ID not in run("addon", "list", OTHER_GAME_ID)
    listed = run("addon", "list", GAME_ID).splitlines()
    assert set(listed) >= {f"dlc {ADDON_ID} 1.0.0.0", f"mod {ADDON_ID} 1.0.0.0"}, listed

    installed_dlc = root / "addons" / GAME_ID / "dlc" / f"{ADDON_ID}.zdlc"
    assert installed_dlc.read_bytes() == contents
    installed_dlc.write_bytes(corrupt.read_bytes())
    check_status("dead")
    run("run", reader, succeeds=False)
    run("addon", "remove", GAME_ID, "dlc", ADDON_ID)
    assert not installed_dlc.exists()
    assert f"mod {ADDON_ID} 1.0.0.0" in run("addon", "list", GAME_ID).splitlines()
    dlc.write_bytes(contents)
    run("addon", "install", dlc)
    check_status("alive")

    invalid = root / "invalid"
    create_addon(invalid, "../invalid")
    run("package", "dlc", invalid, "Invalid", succeeds=False)
    (invalid / "game-addon.txt").unlink()
    run("package", "mod", invalid, "MissingTarget", succeeds=False)
    (invalid / "game-addon.txt").write_text(f"{GAME_ID}\n{OTHER_GAME_ID}\n", encoding="utf-8")
    run("package", "mod", invalid, "MultipleTargets", succeeds=False)
    (invalid / "game-addon.txt").write_text("con\n", encoding="utf-8")
    run("package", "mod", invalid, "ReservedTarget", succeeds=False)
    (invalid / "game-addon.txt").write_text(GAME_ID + "\n", encoding="utf-8")
    (invalid / "Assets" / "native.dll").write_bytes(b"dummy fixture, never executable")
    run("package", "mod", invalid, "WithLibrary", succeeds=False)
    run("package", "dlc", dlc_project, "SourceOnly", "--unbytecode", succeeds=False)
    run("package", "dlc", dlc_project, "Standalone", "--target", "SXR", succeeds=False)
    check_status("alive")

    # The desktop default roots can be exercised inside a fake user profile.
    default_env = env.copy()
    del default_env["ZSHARP_ADDON_HOME"]
    game_data, legacy_data = default_addon_paths(profile)
    manual_dlc = game_data / GAME_ID / "dlc" / "ExpansionPack.zdlc"
    manual_mod = game_data / GAME_ID / "mods" / "mod1.zmod"
    misplaced_dlc = game_data / OTHER_GAME_ID / "dlc" / "WrongGame.zdlc"
    for archive in (manual_dlc, manual_mod, misplaced_dlc):
        archive.parent.mkdir(parents=True)

    shutil.copyfile(dlc, misplaced_dlc)
    shutil.copyfile(dlc, manual_mod.parent / "WrongFolder.zdlc")
    shutil.copyfile(mod, manual_dlc.parent / "WrongKind.zdlc")
    shutil.copyfile(corrupt, manual_dlc.parent / "Damaged.zdlc")
    assert not run("addon", "list", GAME_ID, custom_env=default_env).strip()
    assert not run("addon", "list", OTHER_GAME_ID, custom_env=default_env).strip()
    check_status("dead", custom_env=default_env)
    check_status("dead", script=other_probe, custom_env=default_env)

    shutil.copyfile(dlc, manual_dlc)
    shutil.copyfile(mod, manual_mod)
    check_status("alive", custom_env=default_env)
    check_status("alive", "run-bytecode", compiled, custom_env=default_env)
    check_status("dead", script=other_probe, custom_env=default_env)
    assert run("run", reader, custom_env=default_env).rstrip("\n") == ASSET.decode("ascii")
    listed = run("addon", "list", GAME_ID, custom_env=default_env).splitlines()
    assert set(listed) == {f"dlc {ADDON_ID} 1.0.0.0", f"mod {ADDON_ID} 1.0.0.0"}, listed

    manual_dlc.unlink()
    manual_mod.unlink()
    check_status("dead", custom_env=default_env)

    legacy_dlc = legacy_data / GAME_ID / "dlc" / f"{ADDON_ID}.zdlc"
    legacy_mod = legacy_data / GAME_ID / "mod" / f"{ADDON_ID}.zmod"
    for source, destination in ((dlc, legacy_dlc), (mod, legacy_mod)):
        destination.parent.mkdir(parents=True)
        shutil.copyfile(source, destination)
    check_status("alive", custom_env=default_env)
    assert run("run", reader, custom_env=default_env).rstrip("\n") == ASSET.decode("ascii")
    listed = run("addon", "list", GAME_ID, custom_env=default_env).splitlines()
    assert set(listed) == {f"dlc {ADDON_ID} 1.0.0.0", f"mod {ADDON_ID} 1.0.0.0"}, listed

    replacement_asset = "text from the replacement DLC"
    settings = dlc_project / "project.zsettings"
    settings.write_text(
        settings.read_text(encoding="utf-8").replace("Version: [1.0.0.0]:", "Version: [2.0.0.0]:"),
        encoding="utf-8",
    )
    (dlc_project / "Assets" / "content.txt").write_text(replacement_asset, encoding="utf-8")
    run("package", "dlc", dlc_project, "Replacement")
    replacement_dlc = dlc_project / "Packages" / "Replacement.zdlc"
    shutil.copyfile(replacement_dlc, manual_dlc)
    assert run("run", reader, custom_env=default_env).rstrip("\n") == replacement_asset
    listed = run("addon", "list", GAME_ID, custom_env=default_env).splitlines()
    assert sorted(listed) == [f"dlc {ADDON_ID} 2.0.0.0", f"mod {ADDON_ID} 1.0.0.0"], listed

    run("addon", "install", dlc, custom_env=default_env)
    run("addon", "install", mod, custom_env=default_env)
    default_installed_dlc = manual_dlc.with_name(f"{ADDON_ID}.zdlc")
    default_installed_mod = manual_mod.with_name(f"{ADDON_ID}.zmod")
    assert default_installed_dlc.read_bytes() == contents
    assert default_installed_mod.read_bytes() == mod.read_bytes()
    assert run("run", reader, custom_env=default_env).rstrip("\n") == ASSET.decode("ascii")

    run("addon", "remove", GAME_ID, "dlc", ADDON_ID, custom_env=default_env)
    assert not default_installed_dlc.exists()
    assert not legacy_dlc.exists()
    assert manual_dlc.read_bytes() == replacement_dlc.read_bytes()
    check_status("alive", custom_env=default_env)
    manual_dlc.unlink()
    check_status("dead", custom_env=default_env)

    if sys.platform.startswith("linux"):
        fallback_env = default_env.copy()
        del fallback_env["XDG_DATA_HOME"]
        fallback_dlc = (profile / ".local" / "share" / "zsharp" / "GameData"
                        / GAME_ID / "dlc" / manual_dlc.name)
        fallback_dlc.parent.mkdir(parents=True)
        shutil.copyfile(dlc, fallback_dlc)
        check_status("alive", custom_env=fallback_env)
        check_status("dead", custom_env=default_env)


if __name__ == "__main__":
    executable = Path(sys.argv[1]).resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="zsharp-game-addons-") as directory:
        exercise(executable, Path(directory))
    print("Compiled packaging, manual install paths, integrity and per-game DLC checks passed")
