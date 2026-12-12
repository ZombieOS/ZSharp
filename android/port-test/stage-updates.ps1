param(
    [Parameter(Mandatory)] [string]$AndroidApk,
    [Parameter(Mandatory)] [string]$QuestApk,
    [Parameter(Mandatory)] [string]$OutputDirectory,
    [string]$Aapt2 = 'aapt2'
)

$ErrorActionPreference = 'Stop'
$baseUrl = 'https://downloads.zsharp.zombieos.com/android'
$stageRoot = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)
$variants = [ordered]@{
    'com.zombieos.zsharp.player' = @{ Path = $AndroidApk; Name = 'ZSharp-Android-Player.apk' }
    'com.zombieos.zsharp.vrplayer' = @{ Path = $QuestApk; Name = 'ZSharp-Standalone-VR-Player.apk' }
}
$players = [ordered]@{}
$files = @()
foreach ($package in $variants.Keys) {
    $variant = $variants[$package]
    $path = (Resolve-Path -LiteralPath $variant.Path).Path
    $badging = & $Aapt2 dump badging $path
    if ($LASTEXITCODE -ne 0) { throw "Could not inspect $path" }
    $header = $badging | Select-String '^package:' | Select-Object -ExpandProperty Line
    if ($header -notmatch "^package: name='([^']+)' versionCode='([0-9]+)' versionName='([0-9]+(?:\.[0-9]+){1,3}(?:-beta[1-9][0-9]*)?)'") {
        throw "Invalid package metadata in $path"
    }
    $versionCode = [long]$Matches[2]
    $versionName = $Matches[3]
    if ($Matches[1] -ne $package -or $versionCode -lt 1 -or $versionCode -gt 2100000000) {
        throw "Unexpected package identity or version in $path"
    }
    if (-not ($badging -match "^uses-permission: name='android.permission.REQUEST_INSTALL_PACKAGES'") -or
        -not ($badging -match "^native-code: 'arm64-v8a'")) {
        throw "Expected a sideload ARM64 player in $path"
    }
    $artifact = Get-Item -LiteralPath $path
    if ($artifact.Length -le 0 -or $artifact.Length -gt 128 * 1024 * 1024) {
        throw "APK size is outside the update limit in $path"
    }
    $digest = (Get-FileHash -Algorithm SHA256 -LiteralPath $path).Hash.ToLowerInvariant()
    $key = "releases/$versionCode/$($variant.Name)"
    $destination = Join-Path $stageRoot "android/$key"
    if (Test-Path -LiteralPath $destination) {
        $existing = (Get-FileHash -Algorithm SHA256 -LiteralPath $destination).Hash
        if ($existing -ne $digest) {
            throw "The staged version code already has different bytes at $destination. Increment the version code."
        }
    }
    $files += [pscustomobject]@{ Source = $path; Destination = $destination; Digest = $digest }
    $players[$package] = [ordered]@{
        versionCode = $versionCode
        versionName = $versionName
        url = "$baseUrl/$key"
        sha256 = $digest
        size = $artifact.Length
    }
}

foreach ($file in $files) {
    New-Item -ItemType Directory -Path (Split-Path -Parent $file.Destination) -Force | Out-Null
    if (-not (Test-Path -LiteralPath $file.Destination)) {
        $payload = "$($file.Destination).$([guid]::NewGuid().ToString('N')).tmp"
        try {
            [System.IO.File]::Copy($file.Source, $payload)
            if ((Get-FileHash -Algorithm SHA256 -LiteralPath $payload).Hash -ne $file.Digest) {
                throw "APK changed while staging $($file.Source)"
            }
            [System.IO.File]::Move($payload, $file.Destination)
        } finally {
            if (Test-Path -LiteralPath $payload) { Remove-Item -LiteralPath $payload }
        }
    }
    if ((Get-FileHash -Algorithm SHA256 -LiteralPath $file.Destination).Hash -ne $file.Digest) {
        throw "Staged APK no longer matches its expected digest at $($file.Destination)"
    }
}
$manifestPath = Join-Path $stageRoot 'android/players.json'
$body = [ordered]@{ schema = 1; players = $players } | ConvertTo-Json -Depth 5
$temporary = "$manifestPath.$([guid]::NewGuid().ToString('N')).tmp"
try {
    [System.IO.File]::WriteAllText($temporary, $body + "`n", [System.Text.UTF8Encoding]::new($false))
    Move-Item -LiteralPath $temporary -Destination $manifestPath -Force
} finally {
    if (Test-Path -LiteralPath $temporary) { Remove-Item -LiteralPath $temporary }
}
Write-Output $manifestPath
