[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string] $SourceDirectory,
    [Parameter(Mandatory = $true)]
    [string] $Archive
)

$ErrorActionPreference = 'Stop'
$interopSource = (Resolve-Path -LiteralPath $SourceDirectory).Path
$interopArchive = [IO.Path]::GetFullPath($Archive)
$requiredHelpers = @(
    'java/zsharp-java-worker.jar',
    'csharp/ZSharp.Interop.Worker.dll',
    'csharp/ZSharp.Interop.Worker.deps.json',
    'csharp/ZSharp.Interop.Worker.runtimeconfig.json',
    'csharp/ZSharp.Interop.dll',
    'python/zsharp_worker.py',
    'python/zsharp_pip.py',
    'ruby/zsharp.rb',
    'ruby/zsharp_worker.rb',
    'go/go.mod',
    'go/zsharp.go',
    'include/zsharp_interop.h',
    'include/zsharp_c.h',
    'include/zsharp_cpp.h',
    'include/zsharp_rust.h',
    'include/zsharp_kotlin.h',
    'rust/zsharp_ffi.rs',
    'kotlin/zsharp_interop.def',
    'kotlin/README.md',
    'kernel/build_iso.py',
    'kernel/manifest.json'
)
foreach ($helper in $requiredHelpers) {
    if (-not (Test-Path -LiteralPath (Join-Path $interopSource $helper) -PathType Leaf)) {
        throw "Required interop helper is missing: $helper"
    }
}
if ((Get-Item -LiteralPath $interopSource).Attributes -band [IO.FileAttributes]::ReparsePoint) {
    throw 'The interop source directory must not be a symbolic link or junction'
}
# Check the staged SDK against this checkout before replacing any existing
# archive. A stale build helper or a modified manifest must not ship.
$kernelSource = Join-Path $interopSource 'kernel'
$kernelInputs = Join-Path $PSScriptRoot '../native/kernel'
if ((Get-Item -LiteralPath $kernelSource).Attributes -band [IO.FileAttributes]::ReparsePoint) {
    throw 'The kernel asset directory must not be a symbolic link or junction'
}
$manifest = Get-Content -LiteralPath (Join-Path $kernelInputs 'manifest.json') -Raw | ConvertFrom-Json -AsHashtable
if ($manifest.schema -ne 1 -or $manifest.files -isnot [Collections.IDictionary] -or !$manifest.files.Count) {
    throw 'Invalid kernel asset manifest'
}
$expected = $manifest.files
foreach ($name in 'build_iso.py', 'manifest.json') {
    $expected[$name] = (Get-FileHash -LiteralPath (Join-Path $kernelInputs $name) -Algorithm SHA256).Hash
}
foreach ($member in Get-ChildItem -LiteralPath $kernelSource -Recurse -Force) {
    if ($member.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw "Kernel assets cannot contain links: $($member.Name)"
    }
    if ($member.PSIsContainer) { continue }
    $relative = [IO.Path]::GetRelativePath($kernelSource, $member.FullName).Replace('\', '/')
    if (!$expected.Contains($relative)) { throw "Unexpected kernel asset: $relative" }
    if ((Get-FileHash -LiteralPath $member.FullName -Algorithm SHA256).Hash -ne $expected[$relative]) {
        throw "Pinned kernel asset SHA-256 mismatch: $relative"
    }
    $expected.Remove($relative)
}
if ($expected.Count) { throw "Missing kernel assets: $($expected.Keys -join ', ')" }
$archiveParent = Split-Path -Parent $interopArchive
New-Item -ItemType Directory -Path $archiveParent -Force | Out-Null
Add-Type -AssemblyName System.IO.Compression
$archiveStream = [IO.File]::Open($interopArchive, [IO.FileMode]::Create, [IO.FileAccess]::Write)
$zip = [IO.Compression.ZipArchive]::new($archiveStream, [IO.Compression.ZipArchiveMode]::Create)
try {
    $members = @(Get-ChildItem -LiteralPath $interopSource -Recurse -File | Sort-Object FullName)
    $archiveNames = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    foreach ($member in $members) {
        if ($member.Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw "Interop archives cannot contain links: $($member.Name)"
        }
        $relative = [IO.Path]::GetRelativePath($interopSource, $member.FullName).Replace('\', '/')
        if ($relative -notmatch '^[A-Za-z0-9_.-]+(?:/[A-Za-z0-9_.-]+)*$' -or
            ($relative.Split('/') | Where-Object { $_ -eq '.' -or $_ -eq '..' -or $_.EndsWith('.') })) {
            throw "Invalid interop archive member: $relative"
        }
        if (-not $archiveNames.Add($relative)) {
            throw "Case-colliding interop archive member: $relative"
        }
        $entry = $zip.CreateEntry('interop/' + $relative, [IO.Compression.CompressionLevel]::NoCompression)
        $destination = $entry.Open()
        $source = [IO.File]::OpenRead($member.FullName)
        try { $source.CopyTo($destination) }
        finally { $source.Dispose(); $destination.Dispose() }
    }
}
finally { $zip.Dispose(); $archiveStream.Dispose() }
$digest = (Get-FileHash -LiteralPath $interopArchive -Algorithm SHA256).Hash.ToLowerInvariant()
[IO.File]::WriteAllText($interopArchive + '.sha256', $digest + [Environment]::NewLine,
    [Text.UTF8Encoding]::new($false))
Write-Host "Interop helper archive: $interopArchive ($($members.Count) files, SHA-256 $digest)"
