# Z# project workflow

## Roles

- The user provides feature ideas, bug reports, and language design decisions.
- Codex implements the requested changes in this workspace, verifies them, and handles publishing when the user says the version is ready.
- When a request leaves routine implementation details open, use the repository's conventions and make a reasonable choice. Ask the user when competing interpretations would change how Z# behaves for its users.

## Development

Start with the [repository map](README.md#where-to-find-things). Keep native code in the matching [source folder](native/README.md), tests in the matching [test suite](tests/README.md), and guides in [docs](docs/README.md). Browser-only tests live in [browser/tests](browser/tests/README.md).

1. Check the workspace and existing changes. Read the relevant project docs, code, and tests before editing.
2. Implement the requested behavior through the normal entry points. Preserve existing behavior outside the requested change and keep the user's existing edits.
3. Run the relevant build and tests. If the change affects Z# syntax, APIs, or behavior, also try a small Z# program that uses it and update the relevant docs or examples.
4. Summarize what changed, which checks passed, and anything that still needs attention.

Keep repository PowerShell and shell scripts in [commands](commands/). [Development](mobile/android/mobile/development/), [Player](mobile/android/mobile/player/) and [Quest](mobile/android/vr/) share [Kotlin sources](mobile/android/shared/src/). Keep Google Play dependencies exclusive to the phone Player and the APK updater exclusive to development builds. See the [Android guide](docs/ANDROID_PORT.md) for builds and tests.

### CMake

Configure with `cmake -S . -B build`, build with `cmake --build build`, and test with `ctest --test-dir build --output-on-failure`. For a multi-config generator, pass the chosen configuration to the build with `--config` and to CTest with `-C`. Use a fresh build directory if an existing CMake cache records an older workspace path.

## Commit credits

Include these three trailers exactly once on every commit Codex creates in this repository, including fixes, documentation, merges and releases. Keep the primary author and any additional credits. Verify the trailers with `git log -1 --format=%B` before pushing.

```text
Co-authored-by: Codex <noreply@openai.com>
Co-authored-by: SirGoofington <SirGoofington@users.noreply.github.com>
Co-authored-by: ruby-kt-kotlin <ruby-kt-kotlin@users.noreply.github.com>
```

## Publishing

- Wait until the user says it is time to release the version. The user will provide the publishing steps.
- Follow those steps and verify that the expected version and artifacts appear at the release destination. Report the release link and version when available.
- If an essential release detail is missing, ask for that detail before publishing.
