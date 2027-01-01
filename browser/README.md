# Browser runtime (bZVM)

[Repository map](../README.md#where-to-find-things) · [Browser syntax](../docs/SYNTAX.md#browser-prototype-1220-development) · [Example](example/) · [Tests](tests/README.md)

| File or folder | What to change here |
| --- | --- |
| [bzvm.js](bzvm.js) | Script loading, browser events and access to the page |
| [runtime.c](runtime.c) | WebAssembly runtime and its interface to the loader |
| [Shared language sources](../native/src/language/) | Parser and bytecode shared with the native VM |
| [build-browser.ps1](../commands/build-browser.ps1) | WebAssembly build inputs and exported functions |
| [tests](tests/) | Browser test scripts and their fixtures |
| [dist](dist/) | Generated files for serving a site. Edit the sources above and rebuild. |

## Call a page function

Generation 2 can [await JavaScript functions](../docs/SYNTAX.md#calling-page-javascript-from-bzvm-2000).
Serve the `browser/` directory over HTTP and open [the greeting demo](example/async/).
Try an empty name to test the error event, then submit another name to retry.
Deploy `dist/bzvm.js` and `dist/bzvm.wasm` together.

## Build and test

From the repo root, configure the native build in `build/` to fetch QuickJS. Then run the browser build in PowerShell with Zig 0.16.0 on your path.

```powershell
cmake -S . -B build
./commands/build-browser.ps1 -Zig zig
$env:ZSHARP_EXPECT_GEN2 = '1'
node browser/tests/tests.mjs
```

Generation 2 is the default. For a Generation 1 compatibility build, pass `-Gen2:$false` and set `$env:ZSHARP_EXPECT_GEN2 = '0'` before running the tests.

The [test guide](tests/README.md) lists the remaining checks and explains how to compare bZVM with a native build.
