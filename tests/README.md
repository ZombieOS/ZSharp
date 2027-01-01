# Testing Z#

[Repository map](../README.md#where-to-find-things) · [Native code](../native/README.md) · [Browser tests](../browser/tests/README.md)

Build from the repository root using the [build instructions](../README.md#build-from-source). CTest runs the suites enabled for your platform and installed tools. Use the directory you built in place of `build`.

```sh
ctest --test-dir build -N
ctest --test-dir build --output-on-failure
ctest --test-dir build -R 'zsharp_(syntax_regressions|json_documents)' --output-on-failure
```

For multi-config builds, add `-C Debug` or the configuration you built.

## Where a test goes

| Area | Suite |
| --- | --- |
| Parsing, syntax, decimals, callbacks and JSON | [language](language/) |
| VM execution, CLI, errors, time and system APIs | [runtime](runtime/) |
| Building, caching and installing packages | [packages](packages/) |
| Freestanding kernel compiler, libraries, boot images and runtime | [kernel suites](packages/kernel/) and [CLI checks](packages/kernel-package-tests.py) |
| Installer, updater and release channels | [installer](installer/) |
| Windows, panels, input and platform services | [desktop](desktop/) |
| Game mechanics, add-ons and controllers | [game](game/), [XR](xr/) |
| Multiplayer and relay | [network](network/) |
| HTTP, server, data and sessions | [web](web/) |
| Speech and audio | [media](media/) |
| Other languages and worker processes | [interop](interop/) |

Put test programs and data in [fixtures](fixtures/). Single-file Z# inputs live in [fixtures/syntax](fixtures/syntax/). A test that needs its own `project.zsettings` gets a project folder under `fixtures/`. Register native tests in [CMakeLists.txt](../CMakeLists.txt).

Additional suites cover the [browser](../browser/tests/README.md), [Android players](android/player/), [robotics](../native/robotics/tests/) and [Python SDK](../python/tests/). Run the [Android checks](../docs/ANDROID_PORT.md#local-checks) for package verification and updates.
