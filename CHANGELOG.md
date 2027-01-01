# Changelog

## 2.0.0.0 - 2027-01-01

### Generation 2

- Build with C23 by default. The packager reuses unchanged scripts and
  eligible functions in `.ztemp`. The first build fills the cache.
- Build [named command-line tools](examples/cli/) with arguments, file
  operations, exit codes and child processes. Use `zsharp pip` to record
  Python dependencies in a project.
- Catch errors with `try`, `catch` and `finally`. Crash reports include
  source locations when available.
- Build [native web applications](docs/NATIVE_WEB.md) with HTTP routes,
  environment variables, sessions, structured logging and JSON. Use
  [SQLite transactions and cryptography](docs/NATIVE_DATA.md) from Z#.
- Create multiple native windows with shared state and custom title bars.
  Windows apps can position panels per monitor and limit redraws to
  changed areas.
- Attach scripts and attributes to game objects, respond to scene changes,
  host multiplayer games with `--headless`, and package
  [mods and DLC](docs/GAME_ADDONS.md).
- Package games for multiple devices. See the
  [Android and standalone VR player guide](docs/ANDROID_PORT.md) for
  device support and testing limits.
- Build [bootable x86_64 kernels](docs/KERNEL.md), call
  [RYPE functions](examples/rype/README.md), and try the
  [Raspberry Pi LED preview](native/robotics/README.md).

### bZVM

- Call page functions with `await JavaScript.call("getGreeting", ["Alex"])`.
  Both immediate values and Promises work. Page authors can limit the
  callable functions with `data-javascript`. See the
  [working example](browser/example/async/).
- Check browser element reads and writes with the desktop compiler.
- Parse and serialize dynamic JSON, including nulls and nested arrays.
- Opt into same-origin credentials and redirects for HTTP requests and
  transfer binary bodies using hexadecimal encoding.

## 1.5.0.0 - 2026-12-01

- Add nested objects and typed `text()` and `number()` arrays to JSON schemas
  in bZVM, ZVM, and dZVM. Parse JSON already in memory with `JSON.parse`
  or pass JSON object text to `JSON.load` in an expression.
- Initialize room text fields from JSON expressions before `Start`, including
  chained reads and text concatenation.

## 1.4.1.2 - 2026-11-17

- Reuse verified files in extracted source packages. Faster CRC checks reduce
  overhead and the loader repairs only the files that are missing or changed.
- Let users pin Z# app launchers from the Linux desktop menu. Pass the launcher
  identity and icon to hosted language integrations so their windows match the
  app's taskbar entry.

## 1.4.1.1 - 2026-11-16

- Add an installable standalone Python package with `from zsharp import call`
  and a reusable `ZSharp` project configuration. Call a noticed function in a
  specific source file, return exact numbers and plain values, and report Z#
  diagnostics as Python exceptions. Find default ZVM installations without
  requiring the terminal PATH to be refreshed.
- Add `zsharp call` for direct source/bytecode function invocation with a
  separate JSON result. Initialize room state without automatic `Start`,
  `Shutdown`, app windows or desktop registration; each call uses a fresh VM.
- Save per-user shell PATH configuration during Linux/macOS installation so
  `zsharp` is available in new terminals. Preserve user configuration and
  update one managed block instead of adding duplicates on reinstall.
- Use the optional `project.zsettings` icon for native app windows and Linux
  dock entries as well as shortcuts and Hub listings. Preserve window design
  icons as a fallback for older projects.
- Bundle the official Z# logo for apps without an icon and for the Hub, so
  the default icon works offline. Repair Linux Hub launcher icons and register
  matching application identities for window grouping.

## 1.4.1.0 - 2026-11-16

- Added native game spring bones for skinned FBX manes, tails, hair and
  accessories. Model files declare ordered bone chains with stiffness,
  damping, world-space gravity, a collision radius and a maximum bend angle.
- Added bone-attached sphere and capsule spring colliders, independent
  simulation for each placed model or AI, and the live `springBonesEnabled`
  status property. Scene changes and large teleports reset spring history.
- Layered spring rotations onto authored `.zanimation` bone poses in the
  shared desktop/PCVR skinning path. Rendering either eye or another pass does
  not advance physics. Added a skinned sample project and regression coverage
  for loading, motion, collisions, reset behavior and mesh deformation.
- Spring configuration requires `ZSharp: [1.4.1.0]:` or newer. Blender/VRM
  add-on physics settings are not imported automatically; export the weighted
  skeleton as FBX and name its chains in the `.zmodel` file.
- Fixed invalid AI model references dereferencing incomplete model data, and
  avoided sorting a null file list in projects with no files of a given type.

## 1.4.0.1 - 2026-11-15

- Moved the official website, installer manifests, Hub logo and runtime
  component downloads from `www.zsharp.zombieos.com` to `zsharp.zombieos.com`.
- Made the runtime explicitly pass the new stable or beta manifest to its
  installed updater. Existing installations that receive this patch from the
  previous host use the new host on subsequent update checks, even if their
  bootstrap executable still has the previous default URL.
- Separated the installer build's future update host from its archive host,
  allowing the previous server to distribute this migration release while
  newly built installers default to the new server.

## 1.4.0.0 - 2026-10-22

- Added desktop C#, Java, Go and Ruby language bridges, using `cs:`, `java:`,
  `go:` and `rb:` imports alongside the existing C++, C, Python, JavaScript,
  Lua, Rust and Kotlin/Native integrations. Java and C# provide opt-in export
  annotations/attributes and persistent workers; Go modules are precompiled
  workers and Ruby modules explicitly register their exports. Java 17+, .NET 8
  and Ruby require their respective installed runtimes; Go users distribute
  their compiled module executable. These integrations are not bZVM features.
  The current installer also installs the checksummed language-helper/SDK
  archive. Upgrades performed by an older installer may omit those support
  files: rerun the 1.4.0.0 installer once before using the new bridges.
- Added shared foreign-object construction, instance field/property access,
  writes, method calls and explicit release, plus synchronous foreign-to-Z#
  callbacks and live Z# object proxies. Objects retain their identity and state
  across calls. Existing native scalar v1 entry points remain compatible; native
  objects/callbacks use the additive v2 ABI. JavaScript and Lua modules now retain
  their runtime state too. The bridge enforces import/visibility rules, rejects
  stale references and unsupported same-worker reentry, preserves tagged exact
  numeric values, and bounds protocol frames to 1 MiB. Language-specific native
  number precision and OS/runtime requirements still apply.

- Fixed equality/inequality checks against `null` rejecting non-null values,
  including device-name availability checks. Other mixed-type comparisons remain
  strict, and ordering comparisons with `null` remain invalid.

- Added imported native desktop Speech, Microphone, Speaker and Desktop APIs:
  queued system/preset speech, optional genuine local voice conditioning,
  startup voice preparation and cached, incremental cloned-voice playback,
  microphone recording/levels, offline recognition with explicitly installed
  models cached in a dedicated worker for repeated input and adaptive
  end-of-utterance detection, per-process
  input/output device selection, and graceful OS application
  and window actions. On Windows, graceful close includes a selected app's
  descendant windows without mistaking same-name helpers for unrelated app
  instances, while preserving normal save/cancel prompts. Desktop automation
  includes verified foreground focusing with a Windows OK/Cancel confirmation
  when automatic switching is denied, focused-window region text entry with
  an acknowledged native click and undoable caret/selection insertion for
  external Windows Unicode Edit/RichEdit controls, normalized multiline text,
  and paced keyboard input for same-process/custom controls without clipboard
  changes or whole-document replacement. Native insertion timeouts never replay
  or fall back and may leave partial or complete text. Actual Windows Notepad
  passed saved-text validation with both reported paragraphs, Unicode and 80
  numbered lines. Desktop automation also includes validated keyboard shortcuts plus
  standalone play/pause, next and previous media keys. Ongoing focus checks and
  no-replay failures protect against redirected or repeated input, subject to
  native permissions and platform capabilities.
  An explicit local
  setup helper provisions optional speech
  components without global package installation; publisher model access may be
  required. Optional model dependencies are not bundled; Linux/macOS
  capabilities and hardware validation remain platform-dependent.
- Added per-project `LaunchAtStart` login registration for actual source/bytecode/package
  launches, with stable PID identity, opt-out removal and isolated test controls.
  Checking, compiling and packaging do not register an application at login.
- Fixed room-level variables and functions without visibility words being
  rejected instead of inheriting their containing room's visibility. Explicit
  `noticed`/`silent`, file-only rooms and import restrictions keep their meaning.
- Fixed local `status` declarations being rejected inside functions. Status
  initialization and reassignment enforce the normal status value type.
- Added imported `Application.Quit("regular")` / `Application.Quit("tray")`
  modes and native-app tray/menu-bar Show and Exit actions. Tray mode keeps
  scripts running and reports a recoverable warning when the desktop cannot
  provide a tray. New source requires `import ZSharp.Application():` and an
  explicit mode; old bytecode keeps its regular-close behavior.
- Fixed bZVM rejecting HTML pages with more than one Z# entry script. Explicitly
  listed scripts now share one VM, load before startup, and begin their automatic
  `Start[]` brains once in HTML order. A waiting startup task does not prevent
  later entries from starting; imported-only files remain explicit-call helpers.

## 1.3.0.0 - 2026-10-16

- Added experimental Windows PCVR through OpenXR: optional/required VR launch
  modes, stereo GPU rendering for cubes and imported FBX meshes, headset/controller
  poses, controller inputs, retained press/release edges, stick angle/magnitude,
  rig translation/yaw and controller vibration. Requires `ZSharp.XR` imports.
  Initial bindings target Touch controllers. Initial headset testing confirmed
  tracking, trigger input and vibration; broader hardware testing is required.
  This is not standalone Quest support or full renderer feature parity.
  Mixed-reality passthrough is deferred pending compatible-runtime testing.
- Added shared desktop/PCVR mesh posing, material textures, point/spot/directional
  lighting and cached shadow queries, plus GPU texture sampling, alpha blending,
  cutout depth handling, texture batching and conservative stereo cube culling.
  Scene fields and animation syntax are unchanged. The expanded renderer has
  offscreen GPU and shared-scene tests; it still needs headset retesting.
- Added world-space VR game buttons using existing object/event syntax, scaled
  labels, hover backgrounds and independent left/right controller aim pointers.
  Either trigger invokes the primary click action; nearest-button selection
  respects solid geometry and texture cutout holes. Held triggers do not repeat
  or click on hover entry, and focus/tracking/scene changes require release
  before reactivation. Headset-locked UI and automatic pinch activation are not
  included.
- Added optional experimental bare-hand tracking with 26 named joint poses,
  thumb/index pinch strength and per-task press/release input. Controller grip poses stay
  unchanged; tracking/focus loss releases pinch and requires open-to-rearm.
  Hand meshes, physics and pinch-driven UI are not included. Availability is
  conditional on the PC OpenXR runtime; hardware validation is pending.
- Added imported `ZSharp.Gamepad` input for desktop games: physical face-button
  names and device labels, analogue sticks/triggers, stick angle/magnitude,
  D-pad/bumper/system/extra buttons, retained task-local press/release edges,
  hotplug/focus handling and optional 0..100 vibration. Xbox, Nintendo and
  PlayStation mappings use SDL; actual device/driver capabilities vary.
  A Nintendo controller has been hardware-tested; Xbox and PlayStation devices
  have not yet been physically verified.
- Added `AllowedDevices` operating-system restrictions and XR launch settings.
- Fixed empty click actions being interpreted as layout edge positions, which
  pushed Hub controls to the right. The installed-project list now scrolls in
  its own panel without overlapping project details.

- Added shared desktop/browser Time expressions: Unix date conversion,
  human-readable since/until durations, local calendar/time getters, weekday
  names, 12-hour hour formatting, and selectable fractional-second precision.
  Includes strict date validation, explicit timestamp units and UTC offsets.
- Added asynchronous HTTP/HTTPS requests, named cancellation, response headers
  and named text WebSocket connections with message/lifecycle callbacks in
  desktop ZVM and bZVM. Both require explicit networking imports.
- Added browser input/change/submit handlers, latched keyboard press/release
  reads, pointer coordinates, best-effort platform information, input/select
  getters, attribute access and first-N/all duplicate-ID selection.
- Added bZVM JSON schema loading using the existing desktop `JSON.load` syntax,
  including variable filenames, room/local JSON values, typed field reads and
  writes, bracket-key access and exact decimal tokens. Browser downloads are
  asynchronous, same-origin, project-relative, cached and size-limited.
- Added browser `File.read` and `File.exists` for public project assets through
  the same bounded asynchronous download cache; this does not grant local-disk
  or server-side write access.

## 1.2.2.0 - 2026-10-10

- Added the experimental first bZVM prototype, executing Z# bytecode in
  WebAssembly through a reusable JavaScript loader. Visitors do not need the
  desktop ZVM installed.
- Added browser DOM text, inner HTML, input-value and style access, click
  callbacks and inline handlers, plus embedded JavaScript and CSS blocks.
- Added browser project settings discovery and explicit multi-file imports,
  typed function arguments and returns, callback parameters, persistent room
  variables, visibility checks, arrays, Math, Regex and decimal arithmetic.
- Added non-blocking browser waits with preserved locals and nested call stacks,
  independent click tasks, page-exit cancellation and execution safety limits.
  bZVM remains a limited prototype, not full desktop ZVM compatibility;
  native apps/games, language integrations, object/class execution, JSON loading
  and file operations are not included in this browser release.
- Added triple-quoted multiline text literals (`'''...'''`) to Z#.
- Added native UI containers with nested layout, flex/grid support, clipping,
  scrolling and runtime container properties, including gradient backgrounds.
- Added Windows text-input `Submit[...]` callbacks: Enter submits and
  Shift+Enter inserts a newline in multiline inputs. Existing input behavior
  remains unchanged when no submit callback is declared. Linux/macOS input
  submission is not implemented yet.
- Improved Windows native control styling with rounded text inputs and
  dropdowns, styled dropdown options, and rounded text backgrounds.
- Fixed responsive native window layout and control sizing during resizing,
  including automatic dimensions and container-relative placement.
- Fixed transparent native text backgrounds to respect their containing
  background rather than always using the window background.
- Fixed ZSS layout `left`/`right` properties conflicting with click callbacks.

## 1.2.1.0 - 2026-10-07

- Added root `.zignore` package exclusions with ordered Git-style glob rules,
  folder/root patterns and negation for apps, games, source companions and
  dependency packages. Ignore files are not included in the package.

- Added versioned C extension hooks for custom function declarations and named
  configuration blocks, plus queued callback/background-service lifetime support.
  Existing C statement/expression registrations remain compatible.

- Allowed nested expressions such as `File.read(".env")` directly inside custom
  C syntax arguments, including arithmetic and nested function calls.

- Fixed Python state being lost between calls by retaining a shared interpreter
  and loaded modules until ZVM process exit, with serialized calls and bounded
  worker shutdown.

- Added source-only `.zpackage` dependencies and `zsharp package pack`.
  Running scripts and packaging apps/games install declared dependencies from
  local `Dependencies/` packages first, or download missing releases from ZOS
  Store. Includes project-scoped imports, transitive dependencies, and C syntax
  registration before script parsing.

- Added `Regex.test`, `Regex.matches`, and `Regex.replace` with optional flags
  and ordinary text-array results.

- Added native `Math.pow(base, exponent)` with nested expressions and clear
  domain/overflow errors.

- Added C extension `add_expression` registrations for value-producing custom
  syntax in conditions, arithmetic, assignments, and call arguments.
- Allowed distinct custom C syntax patterns to share a namespace while
  rejecting overlapping registrations.
- Fixed C modules losing native state between calls by retaining loaded
  libraries for the process lifetime, matching C++ modules.

- Improved moving-camera/flashlight frame performance by retaining stationary
  lights' exact cube-face shadow visibility results independently of moving
  lights and metallic highlights. Geometry changes invalidate the cache;
  moving lights use live shadow queries. Optional cache storage is bounded.
- Reduced live moving-light shadow work by sharing ray reciprocals during
  spatial traversal, checking nearby blockers first, and sharing rotation
  calculations between shadow-ray endpoints.

- Improved dense-scene rendering by retaining shadow geometry indexes when
  only lights change, avoiding cache invalidation from zero-intensity light
  transforms, and caching exact metallic lighting by camera position.

- Added `File.searchExtension(".ext")`, returning sorted project-relative
  text paths with case-insensitive extension matching, recursive regular-file
  discovery, and normal zero-based indexing. Added local `text()` array values.

- Optimized frame work in large 3D scenes: reused draw-list sorting buffers,
  skipped unnecessary out-of-range/zero-intensity lighting work, and rejected
  distant capsule/box pairs before the exact collision solver. Existing
  transparency order, lighting appearance, and nearby collision behavior remain.

- Optimized game packaging by sharing a freshly validated scene/object model
  across script checks and startup compilation within each build, rather than
  reloading all scenes for every property expression. Full asset validation
  and package integrity checks are preserved; later builds load fresh data.
- Optimized large-scene loading with amortized object-array growth rather than
  reallocating the complete array for every placement; construction slack is
  trimmed before the runtime instance index is built.

- Added text-based callback calls and dedicated `function` references,
  including local/room variables, function parameters, arguments, returned
  values, and existing foreign-language call targets. Parameterized `Start`
  brains require explicit calls rather than auto-running without arguments.

- Added indexed runtime access to individual scene placements through
  `Scene.Instance.property`, optional placement `instanceId`, and clear
  duplicate/ambiguous identifier errors. Transform edits update live colliders
  and record platform translation for grounded rider carrying.

- Added hardware depth-tested 3D rasterization through SDL_GPU/Vulkan, including
  GPU texture sampling, perspective-correct interpolation, alpha blending,
  reusable upload buffers, and adjacent-material batching. The software depth
  renderer remains a fallback; scene math and lighting remain on the CPU.

- Fixed quadratic render sorting and unnecessary static/static collision
  traversal in larger scenes; added conservative cube frustum culling.
- Optimized shadow queries with conservative segment bounds and unrotated
  caster fast paths while preserving the existing shadow geometry tests.
- Added a spatial shadow-caster index and value-invalidated cube lighting
  cache for dense scenes. Camera-only changes reuse static lighting; changed
  lights/casters refresh it. Projection camera transforms and render sort
  depths are prepared once, and closed opaque cubes skip hidden back faces.
- Added conservative box-collision rejection before oriented contact tests
  and opt-in renderer phase timings for production-scene profiling.
- Fixed `Game.fps` reporting the physics tick rate instead of actual frame
  intervals, and added opt-in frame timing diagnostics.

- Fixed C++ module state being lost between calls, and Windows loading of
  module-local dependent DLLs. C++ modules now remain loaded until process exit.
- Added chained `else if` conditions.
- Added optional `Shutdown[]` cleanup brains for normal runtime shutdown.
- Added game text/button `font-size` and `Application.Quit:` for normal
  app/game closure from scripts.
- Added game-button `:hover` and `:focus` styles, keyboard focus navigation,
  Enter/Space activation, and color/opacity/scale transitions.
- Added native-window alpha colors, opacity, flat flex/grid layout, expanded
  selectors, and layout-only width/height media queries. Platform verification
  and remaining native-control styling work are still in progress.

## 1.2.0.0 - 2026-09-30

- Fixed clicks not detecting right
- Added buttons to games

## 1.2.0.0 - 2026-09-30

- Added a graphical first-install setup on Windows and macOS while preserving
  the verified downloader and command-line update flags. Linux displays
  Zenity dialogs on supported desktops and retains its terminal fallback.
- Added C interoperability and trusted C modules that register additional Z#
  statement and block patterns without replacing built-in syntax.
- Added a Kotlin/Native module bridge. C and Kotlin modules must be compiled
  for each target platform before packaging; raw source alone is not run.
- Added `.zmodel` FBX-backed model assets with material-slot textures and
  per-scene size and appearance controls.
- Added `.zanimation` clips with keyframes, playback controls, and model and
  skeletal animation.
- Added point, spot, and directional lights; shadows; surface properties;
  and depth-buffered 3D rendering.
- Added `.zai` model-backed entities, waypoint navigation, line-of-sight
  queries, sphere/capsule collision, and static model collision.
- Added a playable 3D development test game for the new systems.
- Fixed rotated 3D box colliders so contacts and separation follow the visible
  X/Y/Z orientation; spheres and capsules also contact rotated boxes. Added
  regression coverage for angled barriers and grounding.

## 1.1.4.0 - unreleased

- Added Rust interoperability using project-qualified imports and same-project
  function calls. Rust modules use a small C-compatible bridge and ship as
  platform-specific compiled libraries in desktop packages.
- Added Rust script creation and highlighting to the Z# editor source.
- Android playback is deferred to 1.1.5.0; this release does not include an
  Android app or runtime.

- Added per-placement width, height, length/depth, color, and texture
  overrides in scene `objects[JSON]` entries. A single `.zobject` definition
  can now be reused with different appearances and sizes.
- Added PNG/BMP texture mapping to native 3D cube faces. Instance colors
  multiply texture colors; use white for the original image colors.
- Updated the Godot-based Z# editor previews and placement controls for
  instance appearance overrides, and added a multi-language New Script action.

## 1.1.3.0 - 2026-09-23

- Added C++ interoperability through portable compiled bridge modules.
- Added platform-specific native executable startup targets for `.zapp`
  projects, allowing projects such as modified native editors and engines to
  launch through Z# Hub.
- Made custom uninstall windows optional while continuing to require a startup
  window for applications that use native Z# windows.
- Added clear errors when a native application has no build for the current
  operating system and architecture.

## 1.1.2.3 - 2026-09-21

- Fixed native Math results occasionally being serialized in scientific
  notation, which Z# number expressions intentionally do not accept.
- Native Math now returns ordinary decimal number text and normalizes harmless
  floating-point trig residue near zero to `0`.
- Added regression coverage for camera-relative movement calculations around
  90-degree and 180-degree camera yaw.

## 1.1.2.2 - 2026-09-21

- Added native `Math.sin`, `Math.cos`, `Math.tan`, `Math.sqrt`, `Math.abs`,
  `Math.min`, `Math.max`, `Math.radians`, and `Math.degrees` expressions.
- Added the native scalar math needed for camera-relative 3D movement and
  diagonal movement normalization without Python, JavaScript, or Lua.
- Added version gating, runtime validation, and regression coverage for native
  Math expressions.

## 1.1.2.1 - 2026-09-21

- Fixed native 3D camera orientation so combined pitch and yaw remain
  independent when rotating through the backwards-facing direction.
- Fixed the horizon tilting or inverting near 180 degrees of yaw when
  `cameraRotationZ` is zero.
- Added regression coverage for a pitched first-person camera at 180 degrees
  of yaw.

## 1.1.2.0 - The Lua Update - 2026-09-21

- Added embedded Lua 5.5.1 interoperability without requiring a separate Lua
  installation, with project-scoped `lua:` imports and Z# function calls.
- Added text, number, status, null, `text[]`, and `number[]` value conversion
  between Z# and Lua.
- Added guarded Lua memory and execution limits plus Lua tracebacks in native
  Z# failure reports.
- Changed native 3D cubes from hollow edge outlines to clipped, depth-ordered
  solid faces with simple face shading.
- Completed native 3D camera pitch/yaw/roll, runtime mouse delta and capture,
  XYZ object rotation, camera-space depth ordering, `COLLIDER3D` grounding,
  and kinematic moving-platform support while preserving 2D behavior.
- Added safe project-relative text file reading, writing, appending, and
  existence checks.
- Added regression coverage for Lua imports, calls, errors, version gating,
  and solid cube projection.
- Expanded the shared Z# Language Test app to test Python, JavaScript, and Lua
  from one window.

## 1.1.1.0 - The JavaScript Update - 2026-09-18

- Added embedded JavaScript interoperability without requiring Node.js,
  including synchronous functions, immediately-resolving async functions,
  Unicode values, text/number arrays, guarded memory/stack use, and detailed
  JS stack traces.
- Fixed persistent room-level text and number state.
- Fixed UTF-8 rendering and dynamic text wrapping, height, and scrolling.
- Added normal-text alignment plus programmatic input clearing and focus.
- Fixed runtime text relayout and alignment consistency across Windows, Linux,
  and macOS when chat-style content changes.
- Expanded native Z# failure reports with call-chain context.
- Added native dropdown/select controls with readable and mutable selections.
- Added simple horizontal and vertical UI anchors for responsive layouts.
- Fixed native 3D cubes disappearing into a black screen, including cubes
  crossing the camera near plane and the documented default cube size.
- Added 3D regression coverage for XYZ transforms, camera position/FOV,
  Z-axis properties, dynamic/static bodies, and `COLLIDER3D` projects.

## 1.1.0.1 - Window text setter fix - 2026-09-15

- Window text properties now accept text variables directly, such as
  `Startup.ChatOutput.content.set: Response:`.
- Bytecoded apps now keep the underlying Z# launch error in Hub messages and
  runtime failure logs instead of reporting only a generic launch failure.

## 1.1.0.0 - Python interoperability - 2026-09-14

- Added Python source files to Z# projects with project-scoped `py:` imports.
- Added calls from Z# into explicitly exported Python functions, including
  text, number, status, and null values.
- Added a lazily loaded bundled Python runtime, so users do not need to install
  Python separately and idle Z# apps do not carry Python's memory cost.
- Existing installations updated by a pre-1.1 updater automatically download
  and verify the missing Python component the first time Python is used.
- Added Python exceptions and tracebacks to Z# runtime errors.
- Added a shared language-interoperability test app, beginning with Python.

## 1.0.2.5 - Text input and ZSS patch - 2026-09-09

- Added direct `fontSize`, `maxLength`, `textAlign`, and `textTransform`
  properties for text inputs.
- Added ZSS `text-align`, `text-transform`, `max-length`, `width`, `height`,
  and `background-color` declarations.
- Text inputs can force uppercase or lowercase characters as the user types.
- Added case-insensitive `allowedCharacters` lists that reject unlisted typed
  or pasted characters.

## 1.0.2.4 - JSON patch - 2026-09-09

- Apps and games may target future Z# versions, while launch-time checks keep
  them from opening on an older installed runtime.
- Added typed custom JSON schema declarations with text, number, and status
  fields, including JSON keys containing hyphens.
- Added project-relative `JSON.load` values for local and room variables with
  schema validation and normal Z# visibility rules.
- Added inline PNG images to Windows text controls with the
  `<img:path/to/image.png>` marker.
- Reduced native-window flicker caused by frequently updated controls.

## 1.0.2.3 - Developer experience patch - 2026-09-09

- Added calculated live-window property setters and mixed text, number, and
  status concatenation.
- Added built-in random integers, decimals, and percentage chances for games.
- Added direct runtime texture swapping for game objects.
- Added output-only terminal attachment for running installed apps and games.
- Made typed assignments update local variables when a matching local exists.
- Runtime task failures now close the affected window or game and report the
  actual error instead of appearing to freeze silently.

## 1.0.2.2 - Audio and Windows ARM64 updater patch - 2026-09-08

- Fixed Windows ARM64 installers being treated as administrator-only programs,
  which prevented the Z# Hub from starting its updater.
- Hub updater launch failures now include the underlying Windows error code.
- Added scene-owned `.zaudio` sources with WAV playback, volume, pitch, looping,
  and script-controlled playback.
- Packages requiring a newer Z# runtime now show the minimum required version
  instead of failing later on unfamiliar syntax.

## 1.0.2.1 - Game structure and achievements - 2026-09-07

- Reworked games around separate `.zscene`, `.zobject`, and `.zsharp` files,
  with automatic 2D/3D detection and named `input.key.*` controls.
- Added per-scene startup selection, splash screens, project/scene icons, and
  explicit script-owned movement and Escape-key behavior.
- Added persistent achievements with Hub totals and in-game notifications.
- Added Hub cleanup for missing packages, a package-only file picker, and
  settings for automatic, beta, and automatic-beta updates.
- Expanded the test game to a menu and five levels, including moving platforms.
- Known issue: unsigned Windows builds may still show publisher or Defender
  warnings while the Microsoft review and signing work is completed.

## 1.0.2.0 - Gaming and styling update - 2026-09-03

- Added playable 2D and experimental 3D games using SDL3 and Vulkan, with
  physics, collision, input, audio, scenes, objects, and `.zgame` packaging.
- Added Z# Style Sheets (`.zss`) for styling apps and games.
- Introduced the graphical Z# Hub with installed-project management, project
  details, icons, playtime, and last-played information.
- Added the automatic updater, update tray, `zsharp update`, Hub shortcut, and
  `zsharp publish` release-preparation command.
- Added Windows and Linux game support; the MoltenVK macOS path remains
  experimental until tested on Mac hardware.

## 1.0.1.2 - Windows update tray patch - 2026-08-29

- Added the Windows startup/tray update agent with hourly checks and update
  notifications.
- Prevented the updater from downgrading an installed ZVM.
- Preserved registered projects and application data during updates.

## 1.0.1.1 - Window input and scrolling patch - 2026-08-29

- Added multiline text inputs, wrapping controls, cursor/line/character reads,
  and scrollbars that appear only when needed.
- Fixed text flickering over animated backgrounds.
- Made apps and Desktop shortcuts launch without opening a terminal.
- Added backward-compatible runtime fixes for older Z1 applications.

## 1.0.1.0 - Window applications - 2026-08-25

- Added cross-platform window scripts with designs, text, buttons, images,
  inputs, callbacks, responsive scaling, gradients, and live property changes.
- Added wildcard imports, concurrent script tasks, and `wait`/`delay`.
- Added project registration plus `.zapp`/`.zgame` packaging, source packages,
  checksums, file associations, installation, launching, and uninstallation.
- Added the cross-platform bootstrap installer, update manifest, test app, and
  initial Z# website.

## 1.0.0.1 - First Z1 release - 2026-08-23

- Added the C17 Z# compiler, bytecode format, and ZVM.
- Added the core language syntax, project settings, imports, decimal behavior,
  bytecode integrity checks, and native-provider integration.
- Added the self-contained `com.zombieos:zsharp:1.0.0.1` Java integration
  library with embedded desktop runtimes.
