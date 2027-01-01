[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$RypeRoot,
    [Parameter(Mandatory)][string]$Output
)
$ErrorActionPreference = 'Stop'
$compiler = (Resolve-Path -LiteralPath "$RypeRoot\target\release\rype.exe").Path
$bootstrap = (Resolve-Path -LiteralPath "$RypeRoot\bootstrap\BootStrap.c").Path
$toolchain = Get-Content -LiteralPath "$PSScriptRoot\..\native\rype\generated\toolchain.txt"
if (-not ($toolchain -contains ("RYPE compiler SHA256 " + (Get-FileHash $compiler).Hash)) -or
    -not ($toolchain -contains ("Original BootStrap.c SHA256 " + (Get-FileHash $bootstrap).Hash))) {
    throw 'Use the RYPE snapshot from native/rype/generated/toolchain.txt or refresh the reviewed runtime first.'
}
$stage = (New-Item -ItemType Directory -Path $Output).FullName
Copy-Item -LiteralPath "$PSScriptRoot\..\native\robotics\RYPE.toml","$PSScriptRoot\..\native\robotics\src" -Destination $stage -Recurse
$source = Join-Path $stage 'src\led.ryp'
[IO.File]::WriteAllText($source, [IO.File]::ReadAllText($source).Replace([string][char]13,''), [Text.UTF8Encoding]::new($false))
& $compiler emit-c $stage --lib --name RzLed
if ($LASTEXITCODE) { throw "RYPE emit-c failed ($LASTEXITCODE)" }
$generated = Join-Path $stage 'target\release'
[IO.File]::WriteAllText("$generated\led.ryp.sha256", (Get-FileHash -LiteralPath $source).Hash.ToLowerInvariant())
Write-Output "Use '$generated' as RYPE_EMIT_DIR for build-robotics.sh."
