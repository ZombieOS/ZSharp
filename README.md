# Z#

Z# is a programming language for scripts, desktop apps, and games. Its compiler turns `.zsharp` files into bytecode for the Z# Virtual Machine (ZVM).

**Generation 2 · 2.0.0.0**

Fresh builds use the stable C23 runtime. On Windows and Linux x86-64, turn on **Beta updates** in Z# Hub to try experimental builds.

## Try Z#

Get Z# for Windows, Linux, or macOS from the [Z# website](https://zsharp.zombieos.com). See the [installation guide](docs/INSTALLING.md) for setup.

[Language guide](docs/SYNTAX.md) · [Examples](examples/) · [All guides](docs/README.md) · [Source map](#where-to-find-things)

Save this as `hello.zsharp` in a new folder.

```zsharp
zsharp = type.script

noticed room Hello[] (
    noticed brain Start[] (
        Print("Hello, world!"):
    )
)
```

Save `project.zsettings` in the same folder.

```zsharp
zsharp = type.settings

Project: "Hello World":
PID: "hello_world":
Version: [1.0.0.0]:
Authors: ["You"]:
Description: "My first Z# project":
ZSharp: [1.0.0.0]:
Dependencies (
):
```

Run `zsharp run hello.zsharp` in that folder. You should see `Hello, world!`.

## Build from source

You'll need CMake 3.21 or newer and a compiler that supports the final C23 language mode, such as Clang 18 or GCC 15. For Visual Studio, configure with the LLVM toolset by adding `-T ClangCL`.

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

For Visual Studio and other multi-config generators, add `--config Debug` to the build command and `-C Debug` to CTest.

Use a fresh build directory if you previously built Gen 1 or a beta. Keep Gen 2 projects at `ZSharp: [2.0.0.0]:`. To test the beta channel locally, use a separate directory.

```sh
cmake -S . -B build-beta -DZSHARP_GEN2_PREVIEW=ON -DZSHARP_BETA_RELEASE_VERSION=2.0.0.0-beta4 -DZSHARP_UPDATE_VERSION=1.99.0.4
cmake --build build-beta
```

The first package build writes a cache in `.ztemp`. Later builds check file contents, reuse unchanged scripts and eligible function bodies, and validate the project again. You can delete the cache between builds.

## Where to find things

| I want to… | Start here |
| --- | --- |
| Write a Z# program | [Guides](docs/README.md), [desktop app](examples/desktop-panels/), [game](examples/test-game/) |
| Change how Z# compiles or runs | [Native source guide](native/README.md), [parser](native/src/language/parser.c), [VM](native/src/vm/vm.c) |
| Work on the browser runtime | [bZVM](browser/README.md), [browser example](browser/example/) |
| Work on a player or device | [Android Player](mobile/android/mobile/player/), [Development](mobile/android/mobile/development/), [Quest](mobile/android/vr/), [iOS and iPadOS](mobile/ios/), [player guide](docs/ANDROID_PORT.md), [Raspberry Pi](native/robotics/README.md) |
| Call Z# from another language | [Python SDK](python/README.md), [Java SDK](java/), [language bridges](docs/SYNTAX.md#languages) |
| Add or run a test | [Test guide](tests/README.md), [browser tests](browser/tests/README.md) |
| Find builds and releases | [Installer](installer/), [build scripts](commands/), [changelog](CHANGELOG.md) |

Z# is licensed under the [Apache License 2.0](LICENSE).
