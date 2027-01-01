"""Run OnSceneChange through the packaged native game runtime."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile


SETTINGS = """zsharp = type.settings
Project: "OnSceneChange Test":
PID: "on_scene_change_test":
Version: [1.0.0.0]:
Authors: ["Z# Tests"]:
Description: "Scene transition regression.":
ZSharp: [1.5.0.0]:
Dependencies (
 zsharpgame:1.0.0.1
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

WATCHER = """zsharp = type.script
noticed room Watcher[] (
 import on_scene_change_test.game.scene():
 noticed brain Start[] (
  Print("scene watcher ready"):
  number Count = 0:
  OnSceneChange (
   Count = Count + 1:
   Print("scene event: " + Game.scene):
   if[Count == 1] ( continue: ) else ()
   loop.end:
  )
  Print("scene watcher finished"):
 )
)

noticed room BusyWatcher[] (
 noticed brain Start[] (
  number Count = 0:
  OnSceneChange (
   Count = Count + 1:
   Print("queued event: " + Count):
   if[Count == 1] ( wait(650ms): ) else ()
   if[Count == 3] ( loop.end: ) else ()
  )
 )
)
"""

DRIVER = """zsharp = type.script
noticed room Driver[] (
 import on_scene_change_test.game.scene():
 noticed brain Start[] (
  wait(250ms):
  Square.scene.set: "Beta":
  Game.scene.set: "Alpha":
  wait(250ms):
  Print("starting first transition"):
  Game.scene.set: "Beta":
  wait(250ms):
  Game.scene.set: "Alpha":
  wait(250ms):
  Game.scene.set: "Beta":
 )
)
"""


def scene(name, placements):
    return f"""zsharp = type.scene
noticed scene {name}[] (
 scene {name} (
  background: #08080B:
  gravityY: 0:
 )
 objects[JSON] (
  [{placements}]
 )
)
"""


def main():
    executable = Path(sys.argv[1]).resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="zsharp-scenes-") as directory:
        root = Path(directory)
        environment = dict(
            os.environ, ZSHARP_SKIP_UPDATE_CHECK="1",
            ZSHARP_SKIP_DESKTOP_INTEGRATION="1", ZSHARP_SKIP_ASSOCIATION_INSTALL="1",
            ZSHARP_PROJECT_REGISTRY=str(root / "projects.json"),
            ZSHARP_PACKAGE_REGISTRY=str(root / "packages.json"),
            ZSHARP_PLAY_STATS_REGISTRY=str(root / "playtime.json"),
            ZSHARP_PACKAGE_CACHE=str(root / "package-cache"),
            ZSHARP_XR_MODE="desktop", ZSHARP_GAME_SOFTWARE="1", ZSHARP_HUB_CONSOLE_ONLY="1",
            SDL_VIDEODRIVER="windows" if sys.platform == "win32" else "offscreen",
            SDL_AUDIODRIVER="dummy")
        project = root / "game"
        project.mkdir()
        (project / "project.zsettings").write_text(SETTINGS, encoding="utf-8")
        (project / "Square.zobject").write_text(OBJECT, encoding="utf-8")
        (project / "Alpha.zscene").write_text(scene(
            "Alpha", '{"id":"Square","name":"Square","location":{"x":0,"y":0}}'),
            encoding="utf-8")
        (project / "Beta.zscene").write_text(scene("Beta", ""), encoding="utf-8")
        (project / "Main.zsharp").write_text(WATCHER, encoding="utf-8")
        driver = project / "Driver.zsharp"

        def run(*arguments):
            try:
                return subprocess.run(
                    [executable, *arguments], cwd=root, text=True, timeout=15,
                    env=dict(environment, ZSHARP_GAME_AUTOCLOSE_MS="1800"),
                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            except subprocess.TimeoutExpired as error:
                raise AssertionError((arguments, error.stdout)) from error

        def play(name, source):
            driver.write_text(source, encoding="utf-8")
            package = run("package", "game", project, name)
            assert package.returncode == 0, package.stdout
            return run("run", project / "Packages" / f"{name}.zgame")

        events = play("SceneChanges", DRIVER)
        assert events.returncode == 0, events.stdout
        observed = [line for line in events.stdout.splitlines() if line.startswith("scene ")]
        assert observed == ["scene watcher ready", "scene event: Beta",
                            "scene event: Alpha", "scene watcher finished"], events.stdout
        queued = [line for line in events.stdout.splitlines() if line.startswith("queued event: ")]
        assert queued == ["queued event: 1", "queued event: 2", "queued event: 3"], events.stdout
        assert events.stdout.index("starting first transition") < events.stdout.index("scene event:"), events.stdout

        failed = play("SceneMissing", DRIVER.replace('Game.scene.set: "Beta":',
                                                      'Game.scene.set: "Missing":', 1))
        assert failed.returncode != 0 and "unknown game scene 'Missing'" in failed.stdout, failed.stdout
        assert "scene watcher ready" in failed.stdout, failed.stdout
        assert "scene event:" not in failed.stdout and "queued event:" not in failed.stdout, failed.stdout

        idle = play("SceneIdle", "zsharp = type.script\nnoticed room Driver[] ()\n")
        assert idle.returncode == 0 and "scene watcher ready" in idle.stdout, idle.stdout
        assert "scene event:" not in idle.stdout and "queued event:" not in idle.stdout, idle.stdout
        assert "scene watcher finished" not in idle.stdout, idle.stdout

        console = root / "console"
        console.mkdir()
        (console / "project.zsettings").write_text(
            SETTINGS[:SETTINGS.index("Dependencies")].replace("on_scene_change_test", "scene_console_test")
            + "Dependencies ():\n", encoding="utf-8")
        entry = console / "Main.zsharp"
        entry.write_text(
            'zsharp = type.script\nnoticed room Main[] ( noticed brain Start[] (\n'
            ' OnSceneChange ( Print("unexpected console scene event"): loop.end: )\n'
            ') )\n', encoding="utf-8")
        nongame = run("run", entry)
        assert nongame.returncode != 0 and "OnSceneChange is available only in games" in nongame.stdout, nongame.stdout
    print("PASS: scene transitions, loop control, game-only use and idle watcher cancellation")


if __name__ == "__main__":
    main()
