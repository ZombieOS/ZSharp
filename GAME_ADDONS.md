# Z# Generation 2 game add-ons

Any `.zgame` developer can create a project for a `.zmod` or `.zdlc`.
An individual add-on targets a game by PID.

## Build

1. Make a separate project directory for the add-on. In its `project.zsettings`,
   give the add-on its own `PID`, set its version, and require
   `ZSharp: [2.0.0.0]:`. Leave `Dependencies` empty.
2. Create `game-addon.txt` at the project root with the target game's PID on
   one line. For example, `maze_runner`.
3. Add assets and, if needed, ordinary `.zsharp` modules. The package build
   compiles those modules and includes the bytecode. Asset-only add-ons are valid.
4. From the add-on project directory, run one of these commands.

```text
zsharp package dlc . ExtraMaps
zsharp package mod . CommunityMaps
```

The output goes to `Packages/ExtraMaps.zdlc` or `Packages/CommunityMaps.zmod`.
Each archive records its kind, target PID, add-on PID and version. Entry
hashes detect corrupted data. Install files from publishers you trust.
Installing an add-on makes it available to the target game. A game handles DLC
in its own scripts and calls `Mod.run()` to validate and dispatch a mod's feed.

## Install on desktop

```text
zsharp addon inspect ExtraMaps.zdlc
zsharp addon install ExtraMaps.zdlc
zsharp addon list maze_runner
zsharp addon remove maze_runner dlc extra_maps
```

Install copies the verified archive into the current user's add-on library.
Installing the same kind and PID for the same game replaces its installed
archive. The original file is separate from the installed copy.

### Copy files manually

Find Z#'s per-user `GameData` folder.

| Platform | Folder |
| --- | --- |
| Windows | `%LOCALAPPDATA%\ZombieOS\ZSharp\GameData` |
| Linux | `$XDG_DATA_HOME/zsharp/GameData`, or `~/.local/share/zsharp/GameData` if unset |
| macOS | `~/Library/Application Support/ZSharp/GameData` |

Inside `GameData`, create a folder named after the game's `PID` from
`project.zsettings`. Use the PID exactly as written. For a game with PID
`mygame1`, copy the files here.

```text
GameData/mygame1/mods/mod1.zmod
GameData/mygame1/dlc/ExpansionPack.zdlc
```

`zsharp addon list mygame1` shows valid add-ons. Z# checks their game ID, kind,
and integrity, then uses the add-on PID inside the archive. If there are two
copies of the same add-on, `GameData` takes priority over the old `addons`
folder. Within a folder the PID-named copy takes priority, followed by the
first matching filename in alphabetical order. To remove a manually named
copy, delete its file from the folder. The CLI `addon remove` command removes
PID-named copies.

Existing files in the old `addons/<game PID>/mod` and `addons/<game PID>/dlc`
folders still work. `ZSHARP_ADDON_HOME` can point to another add-on root.

## Import on Android and Quest

In the Gen 2 player, open the package picker and select a `.zmod` or `.zdlc`.
The player verifies and saves the add-on in its private library. Launch the
matching game separately.

## Use DLC from a game

Put the following inside a room in the game's project. The game's PID comes
from its own `project.zsettings`. Use the add-on PID from the DLC project's
settings.

```zsharp
import ZSharp.DLC():

noticed brain Start[] (
 if[DLC.installed("extra_maps")] (
  text Menu = DLC.readText("extra_maps", "Assets/Menu.txt"):
  Print(Menu):
 ) else ()
)
```

`DLC.installed()` returns `alive` when the matching DLC archive is present and
passes verification. A mod with the same PID has its own install entry.
`DLC.readText()` reads a text asset by its relative path and reports an error
when the asset is unavailable. Use it for menu text, data files, or other
content that the game's own scripts can consume. Keep scripts, settings,
and native code out of the asset paths you read. DLC file presence is a local
feature check. A store purchase or entitlement check needs its own authority.

## Define a mod input

A game with PID `gamesproject` can place `ModDetails.zsmod` in its project root.
Declare a noticed mod room and a noticed brain with the parameters you expect.
When you package the game, Z# generates `MODDING.md` in the project and includes
it in the game archive. The guide lists the game's imports, handlers and
field types and gives a complete mod script for each handler. You can add
game-specific notes outside the generated section. Package filters still apply.

```zsharp
zsharp = type.script:mod

noticed room[Mod] ModDetails[] (
    import ZSharp.Mod():

    noticed brain Details[text Title, text Description, text Version] (
        if[Title == "" or Description == "" or Version == ""] (
            Print("Title, description, and version are required", error):
        ) else (
            Print(Title + " " + Version):
        )
    )
)
```

`Print(message, error):` raises an error from the definition. The game can use
`try` and `catch` around `Mod.run()` to handle rejected mods.

A mod project targeting `gamesproject` can then build this `Details.zsharp`
into its `.zmod`.

```zsharp
zsharp = type.script

noticed room[Mod] Details[] (
    import gamesproject.ModDetails():

    noticed brain Details[] (
        Mod.feed(
            ["Script.zsharp", "Script1.zsharp"],
            ["Script.zsharp", "title":"Test Mod"],
            ["Script1.zsharp", "Description":"This is a test mod!", "Version":"1.0"]
        ):
    )
)
```

Only scripts that call `Mod.feed()` need an import of a game definition.
A `.zmod` can include multiple feed scripts and companion scripts. Give each
feed script its own import for the definition it uses. Z# packages companion
scripts with the mod, and they stay inactive unless the game's mod contract
provides a way to use them.

The import selects the game's definition file. The mod brain name selects the
matching brain inside that definition. The first list names existing
project-relative `.zsharp` paths in the mod. Each following list starts with
one of those paths and gives its named fields. Paths use forward slashes and
their exact capitalization. A listed script can have no group.

The named fields fill the handler's parameters across all groups. Field
names are case-insensitive and each parameter needs one field of its declared
type. You can supply text, numbers and `alive` or `dead` status values. Z#
reports duplicate fields, duplicate groups, missing or unknown fields, and
type mismatches. Existing positional feeds still work.

A submission contains one noticed mod room, one import, and one
zero-argument brain with a single feed of literal values. The runtime reads
those values and calls the game's handler. Add `Script.zsharp` and
`Script1.zsharp` to the mod project before packaging this example.

After the mod is installed, call this from a regular room in the game.
Here `test_mod` is the mod project's PID.

```zsharp
import ZSharp.Mod():

noticed brain Start[] (
    Mod.run("test_mod", "Details.zsharp"):
)
```
