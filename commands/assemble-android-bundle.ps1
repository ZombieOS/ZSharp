# Assemble an unsigned, single-module Android App Bundle from the phone build.
param(
    [Parameter(Mandatory)] [string]$Java,
    [Parameter(Mandatory)] [string]$Bundletool,
    [Parameter(Mandatory)] [string]$Aapt2,
    [Parameter(Mandatory)] [string]$AndroidJar,
    [Parameter(Mandatory)] [string]$Manifest,
    [Parameter(Mandatory)] [string[]]$Resources,
    [Parameter(Mandatory)] [string]$Dex,
    [Parameter(Mandatory)] [string]$Staging,
    [Parameter(Mandatory)] [ValidatePattern('\.aab$')] [string]$Output
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$destination = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Output)
$parent = Split-Path -Parent $destination
$work = Join-Path $parent ('bundle-' + [guid]::NewGuid().ToString('N'))
$module = Join-Path $work 'base.zip'
$config = Join-Path $work 'BundleConfig.json'
$candidate = Join-Path $work 'player.aab'
$assetRoot = (Resolve-Path -LiteralPath (Join-Path $Staging 'assets')).Path
$libs = Join-Path $Staging 'lib/arm64-v8a'
$code = Get-ChildItem -LiteralPath $Dex -File -Filter 'classes*.dex' | Sort-Object Name
if ('classes.dex' -notin $code.Name) { throw 'Missing classes.dex in the phone build.' }

New-Item -ItemType Directory -Path $work | Out-Null
try {
    # Relink resources using the same order and SDK as the APK. Android bundles
    # require protobuf XML and resources.pb instead of binary XML and resources.arsc.
    & $Aapt2 link --proto-format -o $module --manifest $Manifest -I $AndroidJar @Resources
    if ($LASTEXITCODE) { throw "AAPT2 failed to link bundle resources ($LASTEXITCODE)." }

    $zip = [IO.Compression.ZipFile]::Open($module, [IO.Compression.ZipArchiveMode]::Update)
    try {
        $original = $zip.GetEntry('AndroidManifest.xml')
        $inputStream = $original.Open()
        try {
            $outputStream = $zip.CreateEntry('manifest/AndroidManifest.xml').Open()
            try { $inputStream.CopyTo($outputStream) } finally { $outputStream.Dispose() }
        } finally { $inputStream.Dispose() }
        $original.Delete()

        foreach ($file in $code) {
            [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, $file.FullName, "dex/$($file.Name)")
        }
        foreach ($name in 'libSDL3.so', 'libzsharp_android_vm.so') {
            [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
                $zip, (Join-Path $libs $name), "lib/arm64-v8a/$name", [IO.Compression.CompressionLevel]::NoCompression)
        }
        foreach ($file in Get-ChildItem -LiteralPath $assetRoot -File -Recurse) {
            $relative = $file.FullName.Substring($assetRoot.Length + 1).Replace('\', '/')
            [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, $file.FullName, "assets/$relative")
        }
    } finally { $zip.Dispose() }

    # Direct mapping requires uncompressed libraries aligned in the resulting APKs.
    $settings = '{"optimizations":{"uncompressNativeLibraries":{"enabled":true,"alignment":"PAGE_ALIGNMENT_16K"}}}'
    [IO.File]::WriteAllText($config, $settings, [Text.UTF8Encoding]::new($false))
    & $Java -jar $Bundletool build-bundle "--modules=$module" "--config=$config" "--output=$candidate"
    if ($LASTEXITCODE) { throw "Could not assemble the Android App Bundle ($LASTEXITCODE)." }
    & $Java -jar $Bundletool validate "--bundle=$candidate"
    if ($LASTEXITCODE) { throw "Invalid Android App Bundle ($LASTEXITCODE)." }

    Move-Item -LiteralPath $candidate -Destination $destination -Force
    Write-Output "Built unsigned Android App Bundle: $destination"
} finally {
    foreach ($file in $module, $config, $candidate) {
        if (Test-Path -LiteralPath $file -PathType Leaf) { Remove-Item -LiteralPath $file }
    }
    [IO.Directory]::Delete($work)
}
