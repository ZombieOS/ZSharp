# Rebuilding the LED preview

Use a private working directory outside the source tree. From the repository
root in PowerShell, choose an unused staging path, then use the RYPE build
identified in `native/rype/generated/toolchain.txt`. This project shares its
library runtime with the pinned RYPE desktop experiment.

```powershell
$work = Join-Path $env:TEMP ("rzvm-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $work
.\commands\emit-robotics.ps1 -RypeRoot ..\RYPE -Output "$work\stage"
Push-Location examples\rzvm-led
try {
    foreach ($name in 'Blink','Toggle') {
        zsharp compile "$name.zsharp" -o "$work\$name.zbc"
        if ($LASTEXITCODE) { throw "Compile failed" }
    }
} finally {
    Pop-Location
}
wsl.exe --exec wslpath -u "$work"
```

Use the printed path as `work` in the Linux commands below. Start at the
repository root with Zig 0.16.0, Python 3 and qemu-aarch64 on PATH. An absolute
`ZIG` environment variable can select the Zig executable. No root access or
GPIO devices are required to build or test.

```sh
set -eu
work=/replace/with/printed/path
for arch in x86_64 aarch64
do
    sh commands/build-robotics.sh "$work/stage/target/release" "$work/$arch" "$arch"
done
python3 native/robotics/tests/test_led.py "$work/x86_64" examples/rzvm-led "$work"
python3 native/robotics/tests/test_led.py "$work/aarch64" examples/rzvm-led "$work" qemu-aarch64 -cpu cortex-a53
sh commands/package-robotics.sh "$work/aarch64" "$work" "$work/output"
```

The two mock binaries use compile-time substitutions for board identification,
GPIO calls and the clock. Only the two ARM64 players ship. The CLI accepts
trusted local files only, restricts output to one GPIO line and evaluates
the full sequence before any hardware access. Hardware is never requested
by `simulate`. An interrupted process attempts to drive low before releasing
the line. Do not use this finite LED preview for safety-critical outputs.
