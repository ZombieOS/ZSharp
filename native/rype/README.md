# RYPE in desktop ZVM

To call your own RYPE library from a Z# project, see the
[`ryp:` guide](../../docs/SYNTAX.md#rype). That feature works independently
of the Hub setting for the experimental VM optimizations below.

Regular builds use C23. A Windows, Linux or macOS Gen 2 desktop build with a
`-betaN` or `-betaN.R` release suffix compiles the pinned RYPE module into ZVM.
Android, core-only builds and bZVM are outside this experiment. Users do not
need a RYPE toolchain or a DLL.

A beta process reads Hub's **Beta updates** preference once at startup.
The default is C23. Switching it off affects the next launch, including when
the installed beta is newer than the stable release. Use `zsharp runtime-info`
to check. The version string stays the same across preference changes.

With the preference on, [decimal.c](../src/language/decimal.c) can call the RYPE
[remainder operation](src/operations.ryp) for integer `%` with a dividend of
at least 48 digits and a divisor of magnitude 1 through 2,147,483,647.
This leaves shorter inputs in C23 because switching to RYPE can take
longer than the calculation itself.
[The bridge](bridge.c) borrows unsigned decimal digits and checks the
returned integer. C23 handles the sign, formatting, errors and fallback if
RYPE declines the input. The beta keeps UTC conversion in C23.

## Reproduce the tests

See [the desktop build instructions](../../docs/INSTALLING.md#local-beta-45-builds)
for a beta build. The normal build uses the files in `generated/`. CMake
checks the hashes of the source and generated files after normalizing line
endings. A stale snapshot stops the build.

To compare a new RYPE compiler, start in the repository root with a trusted
RYPE checkout and a new output directory. Use the same release toolchain,
game support and optimization flags for both builds.

```powershell
$stage = Join-Path $env:TEMP ("zvm-rype-" + [guid]::NewGuid().ToString('N'))
.\commands\stage-rype.ps1 -RypeRoot ..\RYPE -Output $stage
$common = @('-DZSHARP_GEN2_PREVIEW=ON', '-DCMAKE_BUILD_TYPE=Release', '-DBUILD_TESTING=ON')
cmake -S . -B build-control @common
cmake -S . -B build-trial @common "-DZSHARP_RYPE_STAGE=$stage" -DZSHARP_TRIAL_RYPE_REMAINDER=ON
cmake --build build-control --config Release --target zsharp
cmake --build build-trial --config Release --target zsharp zsharp_test_decimal zsharp_test_time zsharp_test_rype
ctest --test-dir build-trial -C Release -R '^zsharp_(decimal|time|rype)$' --output-on-failure
python native/rype/compare.py build-control/Release/zsharp.exe build-trial/Release/zsharp.exe --runs 12 --iterations 50000
```

Adjust executable paths for your generator. The comparison verifies source
and shared bytecode output and alternates launch order. Timings include
process startup and exit. Check `runtime-info` on each build before timing.
The unlabelled development switches `ZSHARP_TRIAL_RYPE_REMAINDER` and
`ZSHARP_TRIAL_RYPE_UTC` operate independently of Hub. The remainder trial
also exercises short inputs and unsigned 32-bit divisors. For the shipping
thresholds use the labelled beta and run the `zsharp_runtime_channel` test
on Linux or macOS. It uses temporary preferences.

## Refresh the pinned module

Review the staged code and tests before replacing the snapshot. Copy
`ZvmTrials.c`, `ZvmTrials.native.h`, `BootStrap.c`, `toolchain.txt` and all
five `.sha256` files into `generated/`, keeping the `src/` subdirectory
for `operations.ryp.sha256`. Keep the matching RYPE license there too.
The staging script includes only the library portion of the bootstrap.
Labelled betas always use the reviewed snapshot. Rebuild and test both
the labelled beta and a clean C23 control before publishing.
