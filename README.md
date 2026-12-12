# Z#

Z# is a programming language for scripts, desktop apps, and games. Its compiler turns `.zsharp` files into bytecode for the Z# Virtual Machine (ZVM).

**Generation 2 Beta 2 · 2.0.0.0-beta2**

On Windows and Linux x86-64, enable **Beta updates** in Z# Hub and select **Check for updates**. The [beta release notes](https://downloads.zsharp.zombieos.com/betas/2.0.0.0-beta2/RELEASE-NOTES.md) cover the changes and player downloads.

## Try Z#

Get Z# for Windows, Linux, or macOS from the [Z# website](https://zsharp.zombieos.com). See the [installation guide](INSTALLING.md) for setup.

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

To build the Gen 2 beta, use this configuration. Keep Gen 2 projects at `ZSharp: [2.0.0.0]:`.

```sh
cmake -S . -B build-beta -DZSHARP_GEN2_PREVIEW=ON -DZSHARP_BETA_RELEASE_VERSION=2.0.0.0-beta2 -DZSHARP_UPDATE_VERSION=1.99.0.2
cmake --build build-beta
```

Package builds cache compiled scripts in the project's `.ztemp` directory. Z# checks source contents on each build, reuses unchanged bytecode, and validates the package against the current project. The directory can be deleted between builds.

## Docs and examples

- [Syntax guide](SYNTAX.md) and [language specification notes](LANGUAGE.md)
- [Desktop apps](SYNTAX.md#apps) and [sample game](examples/test-game/)
- [Python SDK](python/README.md), [Java SDK](java/), and [language bridges](SYNTAX.md#languages)
- [Bytecode format](BYTECODE.md), [browser prototype](SYNTAX.md#browser-prototype-1220-development), and [Android port](ANDROID_PORT.md)
- [Changelog](CHANGELOG.md)

Z# is licensed under the [Apache License 2.0](LICENSE).
