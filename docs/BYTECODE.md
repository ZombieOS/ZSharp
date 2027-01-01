# Z# bytecode identity and integrity

Format `0.35` is emitted only for modules importing `ZSharp.JavaScript`.
Other modules continue to use `0.34`. The new `ZOP_BROWSER_AWAIT_JS` (91)
stores a length-prefixed function path, a u32 argument count (0–64) and
a u8 discard flag (1 for a statement, 0 for an expression). The arguments
are evaluated in order before the instruction. The reader validates the
path, count, flag, format and room import. Only bZVM executes the call.

Generation 2 Beta 2 optionally appends a source map to format `0.34`.
The map starts with `ZSL1` and a project-relative source path. It stores a
body-start line and a count of source locations for each function in room
order. Each location is a triple of u32 instruction index, line, and
column. The existing whole-file hash covers the map. Beta 1 readers run the
existing instruction stream unchanged, and Beta 2 readers can still run
older files without the map.

Format `0.34` adds `ZOP_MOD_FEED_GROUPED` (90). Its u32 operand counts the
preceding literal instructions. These start with a numeric script count and
text paths. Each group adds a text path, a numeric field count, and pairs of
text field names and literal values. Readers retain support for positional
feeds and earlier formats.

Format `0.33` adds the `type.script:mod` script kind (5) and marks
`room[Mod]` in bit 2 of the room flags. `ZOP_MOD_FEED` (88) stores the
argument count. `ZOP_MOD_RUN` (89) consumes the add-on ID and source module
path from the stack. Readers retain earlier format support.

Format `0.32` adds `ZOP_DLC_INSTALLED` (86) and `ZOP_DLC_READ_TEXT` (87).
Both have no encoded operands. The first consumes a text DLC ID and pushes a
status. The second consumes a text DLC ID and a relative asset path in source
order and pushes the asset's text. Readers retain earlier format support.

Format `0.31` adds native API calls (opcode 79), JSON serialization (80),
and exception regions (81–85). Native API calls store the operation name,
expression-result flag, and argument count. An exception region stores
the catch, finally, and end instruction offsets, with zero for an absent
catch or finally. Catch stores the error binding name. JSON schemas use bit
7 of the field type for optional fields. Readers retain support for earlier
supported formats.

Format `0.30` adds game object attachment attributes. Bit 1 of the
serialized room flags (whose bit 0 indicates a horde room) marks an
attribute declaration. For marked rooms, after the JSON schemas, the
room stores a u32 attribute count followed by the declared field-name
strings. `ZOP_LOAD_ATTR` (78) carries one field-name string and pushes the
current placement's attribute value. Readers retain support for `0.29`
and previously supported formats.

Format `0.29` adds the game-only `ZOP_SCENE_WATCH` (76) and
`ZOP_SCENE_WAIT` (77) instructions. Both have no operands and leave the value
stack unchanged. Watch records the current scene generation in the function
frame. Wait suspends the game task until the next scene change; the compiled
`OnSceneChange` loop jumps back to Wait after each iteration. Readers retain
support for `0.28` and previously supported formats.

Format `0.28` adds the native `ZOP_MULTIPLAYER` instruction (75). Its payload
is a u32 operation selector, a u32 argument count, and a u8 result flag.
It consumes arguments in source order. The result flag is 1 for expressions
that push the operation's result and 0 for standalone statements. Readers
retain support for `0.27` and previously supported formats.

Online relay operations use the existing payload. Selector 11 is `hostOnline`
with three or four arguments, 12 is `joinOnline` with four arguments, and 13 is
`inviteCode` with none. Runtimes without online relay support reject those
selectors.

Format `0.27` adds nested object and array types to JSON schema fields.
An object field (type 5) carries a u32 field count followed by its recursively
encoded fields. Text arrays (type 3) and number arrays (type 6) carry only the
field name and type, like scalar fields. `ZOP_JSON_PARSE` (74) carries a schema
name, consumes a JSON text value, and pushes the typed object. Readers retain
support for `0.26` and previously supported formats.

Format `0.26` adds `ZOP_SYSTEM` (73), carrying an operation-name string and
a u32 argument count. Arguments are evaluated and pushed in source order;
the opcode consumes them and, for property reads, pushes the result type
defined by that operation. Operations cover native Speech, Microphone, Speaker
and Desktop APIs, require the corresponding explicit room import and project
Z# 1.4.0.0, and are not supported by bZVM. Readers retain support for `0.25`
and previously supported formats.

Format `0.25` adds `ZOP_STORE_LOCAL_STATUS` (72), carrying the local variable's
name string. It consumes a status stack value and stores a typed local status;
later assignments must preserve that type. This supports initialized local
`status` declarations using the existing source syntax. Readers retain support
for `0.24` and previously supported formats.
Projects using this typed local instruction require Z# 1.4.0.0 or newer.

Format `0.24` adds `ZOP_APPLICATION_QUIT_MODE` (71), with no instruction
payload. It consumes one text stack value, exactly `regular` or `tray`.
New source requires `ZSharp.Application` in the using room and Z# 1.4.0.0.
The older operandless `ZOP_APPLICATION_QUIT` (60) keeps its regular-close
semantics when older bytecode is loaded directly. Readers retain support for
`0.23` and previously supported formats. This does not by itself preserve an
older package containing bare `Application.Quit:` source: packaged startup,
callback and shutdown discovery can also parse the bundled source. Such
packages currently need source migration and rebuilding for this change.

Format `0.23` adds `ZOP_NETWORK` (70), carrying an operation string, a u32
expression-result flag and a u32 argument count. Arguments are stack values;
HTTP request fields are alternating names/values, and callbacks are target text.
Readers retain support for `0.22`.

Format `0.22` adds `ZOP_TIME` (69), carrying a u32 method selector and u32
argument count. Arguments are pushed in source order. Selectors 1..12 are
since, until, convert, getYear, getMonth, getDay, getWeek, getHour, getMinute,
getSecond, getMS and getHour().formatted. Readers retain support for `0.21`
and previously supported formats. Time requires Z# 1.2.3.0.

Format `0.21` adds `ZOP_REGEX` (65), carrying a u32 operation selector
(1=test, 2=matches, 3=replace) and u32 argument count. Arguments are pushed
in source order; an optional final text argument supplies flags. The reader
retains support for `0.20` and previously supported older formats.

Format `0.20` adds `ZOP_FILE_SEARCH_EXTENSION` (63, no payload) and
`ZOP_STORE_LOCAL_TEXT_ARRAY` (64, string local name). Readers retain support
for format `0.19` and previously supported older formats.

Format `0.19` adds the `function` value type (9), `ZOP_PUSH_FUNCTION` (61),
and `ZOP_STORE_LOCAL_FUNCTION` (62). References store a validated target name,
not a process-specific pointer. Variable-based calls reuse qualified-call
opcodes with the `@callback` marker: arguments are pushed first, followed by
the callback value, then the call instruction resolves the target and checks
the caller's imports/visibility. The reader continues to accept format `0.18`
as well as its previously accepted legacy formats.

Generation 2 [RYPE calls](SYNTAX.md#rype) reuse the qualified-call encoding.
The operand is `@ryp`, the file is the dotted module path, the room is empty
and the function is the public export name. The library stays outside the
bytecode. Function references use the existing callback mechanism.

Z# 1.0.2.1 automatically embeds two SHA-256 values in each compiled bytecode
file. Neither value is written in `project.zsettings`.

Bytecode format `0.17` adds text-based aliases for live window-property paths.
For example, a text value containing `Main.Design.background` can be used with
`Background.set: #FFFFFF:`. Format `0.16` added direct live window-property and
wait/delay instructions.
Text-input reads use the existing `ZOP_LOAD_PATH` instruction. While a window
callback is active, paths ending in `contents`, `totalcharacters`,
`currentcolumn`, `totallines`, or `currentline` are resolved against the live
native text input; no bytecode-format bump is needed.
It also records the script kind and the complete validated
window model, including imports, UI elements, properties, units, and callback
references. The reader remains compatible with ordinary `0.14`, window
`0.15`, and live-window `0.16` bytecode from earlier builds. The Windows
`zsharpwindow` backend renders
the stored model; Linux and macOS render the same model through their GTK 3 and
AppKit backends.

Normal `.zapp` packages embed an integrity-checked bytecode for the configured
startup window and launch it through the ZVM. A package built with
`--unbytecode` also has a `-unbytecoded.zapp` source companion; that companion
is ZIP-compatible and intentionally runs its validated `.zsharp` startup.

## Project identity

The project identity is stable for a normalized PID. The compiler calculates:

```text
SHA-256("zsharp.project.identity.v1:" + PID)
```

Changing ordinary source code or the project version does not change this
identity. Changing the PID creates a different identity. A future official
registry will reserve each PID for exactly one project owner.

## Build integrity

The build hash covers the complete bytecode file except for the 32-byte field
that stores the hash itself. Recompiling identical input produces the same
hash; changing compiled content produces a different hash.

`zsharp check-bytecode` and `zsharp run-bytecode` check the project identity
and build hash before parsing
or running the program. It also checks that the bytecode PID matches the
current project's `project.zsettings`.

These checks detect corrupt or changed bytecode. They do not prove who
published it, because someone who rewrites a file could also calculate a new
hash. Trusted publisher authentication will require the official registry to
sign project identities and released builds.
