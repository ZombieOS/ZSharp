param(
    [Parameter(Mandatory)] [string]$Cache,
    [Parameter(Mandatory)] [string]$Build,
    [Parameter(Mandatory)] [string]$Aapt2,
    [Parameter(Mandatory)] [string]$Jar
)

$ErrorActionPreference = 'Stop'
$archives = [ordered]@{
    'play/app-update/2.1.0' = '1565E9EF014F7CB7193F0462E4D817480AFF4B333FC7F7E0052BB932CC28820D'
    'play/core-common/2.0.3' = '4303255F152C59B954919BB471D14EE5FED2DF783565DEA8528B08083BA7342B'
    'gms/play-services-basement/18.1.0' = '03BA15F386CF260BDE72FC4010FB89A820C47D51CE63BC09297EABE6CCE09BDD'
    'gms/play-services-tasks/18.0.2' = '03465CF53680DA23D3D4A3995C0329B7F73B211D38791ECB36E591FEBB896664'
}
$dependencies = Join-Path $Build 'play-libs'
$licenses = Join-Path $Build 'staging\assets\licenses'
New-Item -ItemType Directory -Force -Path $Cache,$dependencies,$licenses | Out-Null
$Cache = (Resolve-Path -LiteralPath $Cache).Path
$jars = @()
$resources = @()
# Keep JNI entry points and manifest components. Only the Play APIs in use
# should survive shrinking, not unused dependencies on AndroidX UI classes.
$rules = Join-Path $dependencies 'player.pro'
@'
-dontobfuscate
-dontoptimize
-keep class com.zombieos.zsharp.mobile.** { *; }
-keep class org.libsdl.app.** { *; }
-keep class com.google.android.play.core.common.PlayCoreDialogWrapperActivity { *; }
-dontwarn androidx.annotation.**
-dontwarn org.jetbrains.annotations.**
'@ | Set-Content -LiteralPath $rules -Encoding ASCII

foreach ($coordinate in $archives.Keys) {
    $group, $name, $version = $coordinate.Split('/')
    $artifact = "$name-$version"
    $archive = Join-Path $Cache "$artifact.aar"
    if (!(Test-Path -LiteralPath $archive -PathType Leaf)) {
        $url = "https://dl.google.com/dl/android/maven2/com/google/android/$coordinate/$artifact.aar"
        $download = "$archive.$([guid]::NewGuid().ToString('N')).tmp"
        try {
            Invoke-WebRequest -Uri $url -OutFile $download -UseBasicParsing
            if ((Get-FileHash -LiteralPath $download -Algorithm SHA256).Hash -ne $archives[$coordinate]) {
                throw "SHA-256 mismatch downloading $url"
            }
            Move-Item -LiteralPath $download -Destination $archive
        } finally {
            if (Test-Path -LiteralPath $download) { Remove-Item -LiteralPath $download -Force }
        }
    }
    if ((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash -ne $archives[$coordinate]) {
        throw "SHA-256 mismatch for cached dependency $archive"
    }

    $dir = Join-Path $dependencies $artifact
    New-Item -ItemType Directory -Path $dir -Force | Out-Null
    Push-Location -LiteralPath $dir
    try {
        & $Jar --extract --file $archive | Out-Host
        if ($LASTEXITCODE) { throw "Failed to extract $artifact." }
    } finally {
        Pop-Location
    }
    $jars += Join-Path $dir 'classes.jar'
    $consumerRules = Join-Path $dir 'proguard.txt'
    if (Test-Path -LiteralPath $consumerRules) {
        Get-Content -LiteralPath $consumerRules | Add-Content -LiteralPath $rules -Encoding ASCII
    }
    $res = Join-Path $dir 'res'
    if (Test-Path -LiteralPath $res -PathType Container) {
        $zip = Join-Path $dependencies "$artifact.zip"
        & $Aapt2 compile --dir $res -o $zip | Out-Host
        if ($LASTEXITCODE) { throw "Failed to compile $artifact resources." }
        $resources += $zip
    }
    foreach ($notice in 'LICENSE', 'third_party_licenses.json', 'third_party_licenses.txt') {
        $source = Join-Path $dir $notice
        if (Test-Path -LiteralPath $source) {
            Copy-Item -LiteralPath $source -Destination (Join-Path $licenses "$artifact-$notice") -Force
        }
    }
}
[pscustomobject]@{ Jars = $jars; Resources = $resources; Rules = $rules }
