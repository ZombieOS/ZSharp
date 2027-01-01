param(
    [Parameter(Mandatory=$true)][string]$Zig,
    [switch]$Gen2 = $true
)
$ErrorActionPreference = 'Stop'
$browserRoot = Join-Path (Split-Path $PSScriptRoot -Parent) 'browser'
$repoRoot = Split-Path $browserRoot -Parent
New-Item -ItemType Directory -Force -Path "$browserRoot/dist" | Out-Null
$sources = @('browser/runtime.c', 'native/src/language/time_api.c', 'native/src/projects/settings.c', 'native/src/language/lexer.c', 'native/src/language/parser.c', 'native/src/language/bytecode.c', 'native/src/language/decimal.c', 'native/src/language/hash.c') | ForEach-Object { Join-Path $repoRoot $_ }
$quickjsRoot = Join-Path $repoRoot 'build/_deps/quickjs-src'
if (!(Test-Path -LiteralPath "$quickjsRoot/quickjs.c")) { throw 'Configure the native CMake build first to obtain its pinned QuickJS sources.' }
$sources += @('dtoa.c','libregexp.c','libunicode.c','quickjs.c') | ForEach-Object { Join-Path $quickjsRoot $_ }
$sources += @('-Wl,--export=bzvm_json_path', '-Wl,--export=bzvm_entry', '-Wl,--export=bzvm_js_settle', '-Wl,--export=bzvm_initializing')
$sources += "-DZSHARP_GEN2_PREVIEW=$([int]$Gen2.IsPresent)"
$sources += @('-g0', '-Wl,--strip-debug')
& $Zig cc -target wasm32-wasi -std=gnu23 -O2 -D_GNU_SOURCE -mexec-model=reactor -I "$repoRoot/native/src" -I "$repoRoot/native/include" -I $quickjsRoot @sources '-Wl,-z,stack-size=2097152' '-Wl,--export=bzvm_reset' '-Wl,--export=bzvm_load' '-Wl,--export=bzvm_import_count' '-Wl,--export=bzvm_import' '-Wl,--export=bzvm_run' '-Wl,--export=bzvm_settings' '-Wl,--export=bzvm_project_id' '-Wl,--export=bzvm_project_name' '-Wl,--export=bzvm_start' '-Wl,--export=bzvm_call' '-Wl,--export=bzvm_event' '-Wl,--export=bzvm_resume' '-Wl,--export=bzvm_cancel' '-Wl,--export=bzvm_error' '-Wl,--export=malloc' '-Wl,--export=free' '-Wl,--export-memory' -o "$browserRoot/dist/bzvm.wasm"
if ($LASTEXITCODE) { throw 'bZVM WebAssembly build failed.' }
Copy-Item -LiteralPath "$browserRoot/bzvm.js" -Destination "$browserRoot/dist/bzvm.js" -Force
Copy-Item -LiteralPath "$quickjsRoot/LICENSE" -Destination "$browserRoot/dist/QUICKJS-LICENSE.txt" -Force
