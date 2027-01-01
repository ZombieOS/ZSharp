# Native Z#

[Repository map](../README.md#where-to-find-things) · [Build instructions](../README.md#build-from-source) · [Tests](../tests/README.md)

Start at [main.c](src/main.c) for a command such as `zsharp run`. To follow a script from text to execution, read the [lexer](src/language/lexer.c), [parser](src/language/parser.c), [bytecode format](../docs/BYTECODE.md) and [VM](src/vm/vm.c) in that order.

## Find a feature

| Folder under `src/` | What lives here |
| --- | --- |
| [language](src/language/) | Parsing, bytecode, decimal arithmetic, time and shared helpers |
| [vm](src/vm/) | Instruction execution, runtime errors and crash reports |
| [cli](src/cli/) | Command launchers, filesystem helpers and terminal output |
| [projects](src/projects/) | Settings, dependencies, packaging, registry and publishing |
| [kernel](src/kernel/) | Freestanding parser, C emitter and packaging commands. [Build assets](kernel/) include the ISO helper and Limine |
| [desktop](src/desktop/) | Hub, updater, icons, hardware counters and desktop integration |
| [window](src/window/) | Native windows, painting, layouts and styles |
| [game](src/game/) | Scenes, models, animation, gamepads, rendering and add-ons |
| [xr](src/xr/) | VR input, hands, headset rendering and UI |
| [android](src/android/) | Android player and VM bridge. See also the [Android projects](../mobile/android/) |
| [media](src/media/) | Audio, speech recognition and speech synthesis |
| [network](src/network/) | Multiplayer transport and TLS |
| [web](src/web/) | Native HTTP server, environment variables, data and sessions |
| [interop](src/interop/) | Providers, embedded languages and calls into other runtimes |

## Shared code and other runtimes

- [core](core/) defines the shared CMake target and C23 settings. [include](include/) contains public SDK headers. Internal includes use paths relative to `native/src` when crossing folders.
- [robotics](robotics/README.md) contains rZVM. [rype](rype/README.md) contains the desktop RYPE integration.
- [Python helpers](python/) handle networking, voice and the Python bridge. [Java and C# workers](interop/), [Kotlin](kotlin/) and [Rust](rust/) have their own support files.
- [bZVM](../browser/README.md) compiles some of the same language sources to WebAssembly. Run both sets of tests after changing the parser.
