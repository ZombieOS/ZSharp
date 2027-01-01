# Generate into a private directory. No changes to the compiler or source tree.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$RypeRoot,
    [string]$Output = (Join-Path ([IO.Path]::GetTempPath()) ("zvm-rype-" + [guid]::NewGuid().ToString('N')))
)
$ErrorActionPreference = 'Stop'
$compiler = (Resolve-Path -LiteralPath (Join-Path $RypeRoot 'target\release\rype.exe')).Path
$bootstrap = (Resolve-Path -LiteralPath (Join-Path $RypeRoot 'bootstrap\BootStrap.c')).Path
$dir = (New-Item -ItemType Directory -Path $Output).FullName
Copy-Item -LiteralPath (Join-Path $PSScriptRoot '../native/rype/RYPE.toml') -Destination $dir
Copy-Item -LiteralPath (Join-Path $PSScriptRoot '../native/rype/src') -Destination $dir -Recurse
function Write-LfText([string]$path, [string]$text) {
    [IO.File]::WriteAllText($path, $text.Replace([string][char]13, ''), [Text.UTF8Encoding]::new($false))
}
# Keep the embedded runtime only. Do not ship the bootstrap compiler or CLI.
$runtime = [IO.File]::ReadAllText($bootstrap)
$end = $runtime.IndexOf('#elif defined(RYPE_COMPILER)', [StringComparison]::Ordinal)
if ($end -lt 0 -or $runtime.LastIndexOf('#if defined(RYPE_LIBRARY)', $end) -lt 0) {
    throw 'Review the updated RYPE runtime layout before staging.'
}
$notice = "/* RYPE runtime, Apache-2.0. Z# omits the standalone compiler and CLI. */"
Write-LfText "$dir/BootStrap.c" ($notice + [char]10 + $runtime.Substring(0, $end) + '#endif' + [char]10)
& $compiler emit-c $dir --lib --name ZvmTrials --exclude Unused
if ($LASTEXITCODE -ne 0) { throw "RYPE emit-c failed with code $LASTEXITCODE" }
Copy-Item -LiteralPath (Join-Path $dir 'target\release\ZvmTrials.c') -Destination $dir
Copy-Item -LiteralPath (Join-Path $dir 'target\release\ZvmTrials.native.h') -Destination $dir
foreach ($name in 'RYPE.toml','src/operations.ryp','ZvmTrials.c','ZvmTrials.native.h','BootStrap.c') {
    $path = Join-Path $dir $name
    Write-LfText $path ([IO.File]::ReadAllText($path))
    Write-LfText "$path.sha256" ((Get-FileHash -LiteralPath $path).Hash.ToLowerInvariant() + [char]10)
}
Write-LfText "$dir/toolchain.txt" ("RYPE compiler SHA256 " + (Get-FileHash -LiteralPath $compiler).Hash +
    [char]10 + "Original BootStrap.c SHA256 " + (Get-FileHash -LiteralPath $bootstrap).Hash + [char]10)
Write-Output "Generated RYPE trial files in $dir"
