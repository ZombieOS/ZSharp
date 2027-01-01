"""Exercise per-placement script attributes in a native game."""

from collections import Counter
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


SETTINGS = """zsharp = type.settings
Project: "Object Scripts Test":
PID: "object_scripts_test":
Version: [1.0.0.0]:
Authors: ["Z# Tests"]:
Description: "Placement script regression.":
ZSharp: [1.5.0.0]:
Dependencies (
 zsharpgame:1.0.0.2
):
Window (
 StartScene: "Alpha.zscene":
):
"""

OBJECT = """zsharp = type.object
noticed object Square[] (
 shape: rectangle:
 width: 32:
 height: 32:
)
"""

DRIVER = """zsharp = type.script
noticed room Driver[] (
 import object_scripts_test.game.scene():
 noticed brain Start[] (
  wait(250ms):
  Game.scene.set: "Alpha":
  wait(250ms):
  Print("transition: Beta"):
  Game.scene.set: "Beta":
  wait(500ms):
  Print("transition: Alpha"):
  Game.scene.set: "Alpha":
 )
)
"""

SCRIPT = """zsharp = type.script
noticed room Collision[] (
 noticed Attr[type]:
 number Runs = 0:

 noticed brain Start[] (
  Runs = Runs + 1:
  if[Attr[type] == "floor"] (
   Print("placement floor branch"):
   Self.collisionEnabled.set: dead:
   Self.collider.set: box:
   Self.body.set: static:
   number.set:Self.positionY = 5:
   wait(100ms):
   if[Self.collisionEnabled == dead] (
    Print("floor disabled"):
   ) else ()
   Print("floor collider: " + Self.collider):
   Print("floor body: " + Self.body):
   Print("floor position: " + Self.positionY):
   Self.collisionEnabled.set: alive:
   if[Self.collisionEnabled == alive] (
    Print("floor re-enabled"):
   ) else ()
  ) else (
   Self.collisionEnabled.set: alive:
   Self.collider.set: circle:
   Self.body.set: kinematic:
   wait(100ms):
   if[Self.collisionEnabled == alive] (
    Print(Attr[type] + " stayed enabled"):
   ) else ()
   Print(Attr[type] + " collider: " + Self.collider):
   Print(Attr[type] + " body: " + Self.body):
   Print(Attr[type] + " position: " + Self.positionY):
  )
  Print("placement: " + Attr[type] + " " + Runs):
  wait(850ms):
  Print("late placement: " + Attr[type]):
 )
)
"""

EFFECT = """zsharp = type.script
noticed room Effect[] (
 noticed Attr[effect]:
 noticed brain Start[] (
  Print("placement effect: " + Attr[effect]):
 )
)
"""

TOGGLE = """zsharp = type.script
noticed room Toggle[] (
 noticed Attr[type, collide]:
 noticed brain Start[] (
  status enabled = Attr[collide]:
  Self.collider.set: box:
  Self.collisionEnabled.set: (Attr[collide]):
  if[enabled == alive and Self.collisionEnabled == alive] (
   Print(Attr[type] + " collision alive"):
  ) else if[enabled == dead and Self.collisionEnabled == dead] (
   Print(Attr[type] + " collision dead"):
  ) else ()
 )
)
"""


def placement(name, script, attributes, x=0):
    return {
        "id": "Square", "name": name, "location": {"x": x, "y": 0},
        "scripts": {"script": script, "attr": attributes},
    }


def scene(name, placements):
    return f"""zsharp = type.scene
noticed scene {name}[] (
 scene {name} (
  background: #08080B:
  gravityY: 0:
 )
 objects[JSON] (
  {json.dumps(placements)}
 )
)
"""


def assert_placement_lifecycle(output):
    # The two simultaneous Alpha tasks may start in either order.
    moments = output.split("transition: Beta")
    assert len(moments) == 2, output
    moments = [moments[0], *moments[1].split("transition: Alpha")]
    assert len(moments) == 3, output
    alpha = Counter(["placement: floor 1", "placement: wall 1"])
    for moment, expected in zip(moments, [alpha, Counter(["placement: ceiling 1"]), alpha]):
        observed = Counter(line for line in moment.splitlines() if line.startswith("placement: "))
        assert observed == expected, output
    assert [moment.count("placement effect: glow") for moment in moments] == [1, 0, 1], output
    for message in ("floor disabled", "floor collider: box", "floor body: static",
                    "floor position: 5", "floor re-enabled", "wall stayed enabled",
                    "wall collider: circle", "wall body: kinematic", "wall position: 0"):
        assert [moment.splitlines().count(message) for moment in moments] == [1, 0, 1], output
    assert output.splitlines().count("ceiling stayed enabled") == 1, output
    assert output.count("placement floor branch") == 2, output
    assert "late placement:" not in output, output


def main():
    executable = Path(sys.argv[1]).resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="zsharp-object-scripts-") as directory:
        root = Path(directory)
        project = root / "game"
        source_dir = project / "Scripts"
        source_dir.mkdir(parents=True)
        (project / "project.zsettings").write_text(SETTINGS, encoding="utf-8")
        (project / "Square.zobject").write_text(OBJECT, encoding="utf-8")
        (project / "Main.zsharp").write_text(DRIVER, encoding="utf-8")
        collision = source_dir / "Collision.zsharp"
        collision.write_text(SCRIPT, encoding="utf-8")
        effect = source_dir / "Effect.zsharp"
        effect.write_text(EFFECT, encoding="utf-8")
        alpha = project / "Alpha.zscene"
        alpha.write_text(scene("Alpha", [
            placement("Surface", ["Collision.zsharp", "Scripts/Effect.zsharp"],
                      {"type": "floor", "effect": "glow"}, -24),
            placement("Surface", "Scripts/Collision.zsharp", {"type": "wall"}, 24),
        ]), encoding="utf-8")
        (project / "Beta.zscene").write_text(scene("Beta", [
            placement("Ceiling", "Scripts/Collision.zsharp", {"type": "ceiling"}),
        ]), encoding="utf-8")

        environment = dict(
            os.environ, ZSHARP_SKIP_UPDATE_CHECK="1",
            ZSHARP_SKIP_DESKTOP_INTEGRATION="1", ZSHARP_SKIP_ASSOCIATION_INSTALL="1",
            ZSHARP_PROJECT_REGISTRY=str(root / "projects.json"),
            ZSHARP_PACKAGE_REGISTRY=str(root / "packages.json"),
            ZSHARP_PLAY_STATS_REGISTRY=str(root / "playtime.json"),
            ZSHARP_PACKAGE_CACHE=str(root / "package-cache"),
            ZSHARP_GAME_AUTOCLOSE_MS="1600", ZSHARP_XR_MODE="desktop",
            ZSHARP_GAME_SOFTWARE="1", ZSHARP_HUB_CONSOLE_ONLY="1",
            SDL_VIDEODRIVER="windows" if sys.platform == "win32" else "offscreen",
            SDL_AUDIODRIVER="dummy")

        def run(*arguments):
            try:
                return subprocess.run(
                    [executable, *arguments], cwd=root, text=True, timeout=15,
                    env=environment, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            except subprocess.TimeoutExpired as error:
                raise AssertionError((arguments, error.stdout)) from error

        for name, options in [("ObjectScripts", ()), ("ObjectScriptsSource", ("--unbytecode",))]:
            package = run("package", "game", project, name, *options)
            assert package.returncode == 0, package.stdout
            result = run("run", project / "Packages" / f"{name}.zgame")
            assert result.returncode == 0, result.stdout
            assert_placement_lifecycle(result.stdout)

        settings = project / "project.zsettings"
        settings.write_text(SETTINGS.replace("zsharpgame:1.0.0.2", "zsharpgame:1.0.0.1"),
                            encoding="utf-8")
        older_dependency = run("package", "game", project, "OlderDependency")
        assert older_dependency.returncode != 0 and "1.0.0.2" in older_dependency.stdout, older_dependency.stdout
        settings.write_text(SETTINGS.replace("ZSharp: [1.5.0.0]", "ZSharp: [1.4.1.2]"),
                            encoding="utf-8")
        older_zsharp = run("package", "game", project, "OlderZSharp")
        assert older_zsharp.returncode != 0 and "1.5.0.0" in older_zsharp.stdout, older_zsharp.stdout
        settings.write_text(SETTINGS, encoding="utf-8")

        collision.write_text(SCRIPT.replace("Self.collisionEnabled.set: dead:", "Self.grounded.set: dead:"),
                             encoding="utf-8")
        read_only = run("package", "game", project, "ReadOnlySelf")
        diagnostic = read_only.stdout.lower()
        assert read_only.returncode != 0 and "read-only" in diagnostic and "grounded" in diagnostic, read_only.stdout
        collision.write_text(SCRIPT, encoding="utf-8")

        alpha.write_text(scene("Alpha", [
            placement("Floor", "Collision.zsharp", {}),
        ]), encoding="utf-8")
        missing_field = run("package", "game", project, "MissingAttr")
        diagnostic = missing_field.stdout.lower()
        assert missing_field.returncode != 0 and "attr" in diagnostic and "type" in diagnostic, missing_field.stdout

        alpha.write_text(scene("Alpha", [
            placement("Floor", "Collision.zsharp", {"type": "floor", "extra": "undeclared"}),
        ]), encoding="utf-8")
        unknown_field = run("package", "game", project, "UnknownAttr")
        diagnostic = unknown_field.stdout.lower()
        assert unknown_field.returncode != 0 and "attr" in diagnostic and "extra" in diagnostic, unknown_field.stdout

        effect.write_text(EFFECT.replace("Attr[effect]", "Attr[type]"), encoding="utf-8")
        alpha.write_text(scene("Alpha", [
            placement("Floor", ["Collision.zsharp", "Effect.zsharp"], {"type": "floor"}),
        ]), encoding="utf-8")
        duplicate_field = run("package", "game", project, "DuplicateAttr")
        diagnostic = duplicate_field.stdout.lower()
        assert duplicate_field.returncode != 0 and "attr" in diagnostic and "type" in diagnostic, duplicate_field.stdout

        alpha.write_text(scene("Alpha", [
            placement("Floor", "Collision.zsharp", {"type": "floor"}),
        ]).replace('"type": "floor"', '"type": "floor", "type": "wall"'), encoding="utf-8")
        duplicate_key = run("package", "game", project, "DuplicateAttrKey")
        diagnostic = duplicate_key.stdout.lower()
        assert duplicate_key.returncode != 0 and "duplicate" in diagnostic and "attr" in diagnostic, duplicate_key.stdout

        alpha.write_text(scene("Alpha", [
            placement("Floor", "Scripts/Missing.zsharp", {"type": "floor"}),
        ]), encoding="utf-8")
        missing_script = run("package", "game", project, "MissingScript")
        assert missing_script.returncode != 0 and "missing.zsharp" in missing_script.stdout.lower(), missing_script.stdout

        (project / "Main.zsharp").write_text("zsharp = type.script\nnoticed room Driver[] ()\n", encoding="utf-8")
        (source_dir / "Toggle.zsharp").write_text(TOGGLE, encoding="utf-8")
        alpha.write_text(scene("Alpha", [
            placement("Floor", "Toggle.zsharp", {"type": "floor", "collide": True}, -24),
            placement("Wall", "Toggle.zsharp", {"type": "alive", "collide": False}, 24),
        ]), encoding="utf-8")
        environment["ZSHARP_GAME_AUTOCLOSE_MS"] = "600"
        package = run("package", "game", project, "Toggle", "--unbytecode")
        assert package.returncode == 0, package.stdout
        for filename in ("Toggle.zgame", "Toggle-unbytecoded.zgame"):
            result = run("run", project / "Packages" / filename)
            assert result.returncode == 0, result.stdout
            assert "floor collision alive" in result.stdout, result.stdout
            assert "alive collision dead" in result.stdout, result.stdout

        alpha.write_text(scene("Alpha", [
            placement("Floor", "Toggle.zsharp", {"type": "floor", "collide": 1}),
        ]), encoding="utf-8")
        invalid_value = run("package", "game", project, "InvalidAttrValue")
        assert invalid_value.returncode != 0 and "true, or false" in invalid_value.stdout, invalid_value.stdout

    print("PASS: text and boolean placement attributes, instance utilities, scene task lifetimes and invalid attachments")


if __name__ == "__main__":
    main()
