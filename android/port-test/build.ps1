param(
    [string]$SdkRoot = $env:ANDROID_HOME,
    [string]$BuildRoot,
    [string]$JavaHome = $env:JAVA_HOME,
    [string]$NdkVersion = '30.0.16248370',
    [string]$CmakeVersion = '3.31.6',
    [switch]$StandaloneVr,
    [switch]$Store,
    [switch]$Gen2Preview,
    [ValidateRange(1, 2100000000)] [int]$VersionCode = 2,
    [ValidatePattern('^[0-9]+(?:\.[0-9]+){1,3}(?:-beta[1-9][0-9]*)?$')] [string]$VersionName = '0.2',
    [ValidateRange(1, 64)] [int]$Jobs = 4
)

$ErrorActionPreference = 'Stop'
$repositoryRoot = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..\..')).Path
if (-not $SdkRoot) { $SdkRoot = $env:ANDROID_SDK_ROOT }
if (-not $SdkRoot) { $SdkRoot = Join-Path $env:LOCALAPPDATA 'Android\Sdk' }
if (-not (Test-Path -LiteralPath $SdkRoot -PathType Container)) {
    throw "Android SDK not found at $SdkRoot. Set ANDROID_HOME or pass -SdkRoot."
}
$SdkRoot = (Resolve-Path -LiteralPath $SdkRoot).Path

$variant = if ($StandaloneVr) { 'vr-player' } else { 'player' }
$apkName = if ($StandaloneVr) { 'ZSharp-Standalone-VR-Player.apk' } else { 'ZSharp-Android-Player.apk' }
if ($Store) {
    $variant += '-store'
    $apkName = $apkName.Replace('.apk', '-Store-Test.apk')
}
$buildVariant = $variant
if ($Gen2Preview) {
    if (-not $PSBoundParameters.ContainsKey('VersionCode')) { $VersionCode = 4 }
    if (-not $PSBoundParameters.ContainsKey('VersionName')) { $VersionName = '2.0.0.0' }
    $buildVariant += '-gen2-preview'
    $apkName = $apkName.Replace('.apk', '-Gen2-Preview.apk')
}
$manifestTemplate = if ($StandaloneVr) {
    Join-Path $PSScriptRoot '..\standalone-vr\AndroidManifest.xml'
} else {
    Join-Path $PSScriptRoot 'AndroidManifest.xml'
}
if (-not $BuildRoot) { $BuildRoot = Join-Path $repositoryRoot "build-android-$variant" }
$BuildRoot = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($BuildRoot)

function Resolve-Tool([string]$InstalledPath, [string]$CommandName) {
    if ($InstalledPath -and (Test-Path -LiteralPath $InstalledPath -PathType Leaf)) {
        return (Resolve-Path -LiteralPath $InstalledPath).Path
    }
    if ($CommandName) {
        $tool = Get-Command $CommandName -CommandType Application -ErrorAction SilentlyContinue
        if ($tool) { return $tool[0].Source }
    }
    throw "Missing build tool: $InstalledPath $CommandName"
}

function Invoke-BuildTool([string]$Tool, [string[]]$Arguments) {
    & $Tool @Arguments
    if ($LASTEXITCODE -ne 0) { throw "Build tool failed ($LASTEXITCODE): $Tool" }
}

$ndk = Join-Path $SdkRoot "ndk\$NdkVersion"
$toolchain = Resolve-Tool (Join-Path $ndk 'build\cmake\android.toolchain.cmake')
$llvmTools = Join-Path $ndk 'toolchains\llvm\prebuilt\windows-x86_64\bin'
$strip = Resolve-Tool (Join-Path $llvmTools 'llvm-strip.exe')
$nm = Resolve-Tool (Join-Path $llvmTools 'llvm-nm.exe')
$cmake = Resolve-Tool (Join-Path $SdkRoot "cmake\$CmakeVersion\bin\cmake.exe") 'cmake.exe'
$ninja = Resolve-Tool (Join-Path $SdkRoot "cmake\$CmakeVersion\bin\ninja.exe") 'ninja.exe'
$compileSdk = if ($Store -and -not $StandaloneVr) { '36' } else { '35' }
$buildTools = Join-Path $SdkRoot "build-tools\$compileSdk.0.0"
$aapt2 = Resolve-Tool (Join-Path $buildTools 'aapt2.exe')
$d8 = Resolve-Tool (Join-Path $buildTools 'd8.bat')
$zipalign = Resolve-Tool (Join-Path $buildTools 'zipalign.exe')
$apksigner = Resolve-Tool (Join-Path $buildTools 'apksigner.bat')
$androidJar = Resolve-Tool (Join-Path $SdkRoot "platforms\android-$compileSdk\android.jar")

if ($JavaHome) {
    $env:JAVA_HOME = (Resolve-Path -LiteralPath $JavaHome).Path
    $javac = Resolve-Tool (Join-Path $env:JAVA_HOME 'bin\javac.exe')
    $jar = Resolve-Tool (Join-Path $env:JAVA_HOME 'bin\jar.exe')
    $keytool = Resolve-Tool (Join-Path $env:JAVA_HOME 'bin\keytool.exe')
} else {
    $javac = Resolve-Tool '' 'javac.exe'
    $jar = Resolve-Tool '' 'jar.exe'
    $keytool = Resolve-Tool '' 'keytool.exe'
}

$runtimeBuild = Join-Path $BuildRoot "$buildVariant-native"
$apkBuild = Join-Path $BuildRoot "$buildVariant-apk"
$classes = Join-Path $apkBuild 'classes'
$dex = Join-Path $apkBuild 'dex'
$staging = Join-Path $apkBuild 'staging'
$apkLibraries = Join-Path $staging 'lib\arm64-v8a'
$licenses = Join-Path $staging 'assets\licenses'
$baseApk = Join-Path $apkBuild 'base.apk'
$manifest = Join-Path $apkBuild 'AndroidManifest.xml'
$resources = Join-Path $apkBuild 'resources.zip'
$alignedApk = Join-Path $apkBuild 'aligned.apk'
$outputApk = Join-Path $BuildRoot $apkName
$keystore = Join-Path $BuildRoot "$variant-debug.keystore"
New-Item -ItemType Directory -Force -Path $BuildRoot,$classes,$dex,$apkLibraries,$licenses | Out-Null
& (Join-Path $PSScriptRoot 'configure-manifest.ps1') -Source $manifestTemplate -Destination $manifest `
    -VersionCode $VersionCode -VersionName $VersionName -Store:$Store

$openXr = if ($StandaloneVr) { 'ON' } else { 'OFF' }
$gen2 = if ($Gen2Preview) { 'ON' } else { 'OFF' }
Invoke-BuildTool $cmake @(
    '-S', $repositoryRoot, '-B', $runtimeBuild, '-G', 'Ninja',
    "-DCMAKE_MAKE_PROGRAM=$ninja", "-DCMAKE_TOOLCHAIN_FILE=$toolchain",
    '-DCMAKE_BUILD_TYPE=Release', '-DANDROID_ABI=arm64-v8a',
    '-DANDROID_PLATFORM=android-26', '-DANDROID_STL=c++_static',
    '-DANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=ON',
    '-DZSHARP_BUILD_GAME_RUNTIME=ON', "-DZSHARP_ANDROID_OPENXR=$openXr",
    "-DZSHARP_GEN2_PREVIEW=$gen2", '-DBUILD_TESTING=OFF'
)
Invoke-BuildTool $cmake @('--build', $runtimeBuild, '--target', 'zsharp_android_vm', '--parallel', "$Jobs")

$sdl = Join-Path $runtimeBuild '_deps\sdl3-src'
$sdlJava = Join-Path $sdl 'android-project\app\src\main\java\org\libsdl\app'
$javaSources = @(Get-ChildItem -LiteralPath (Join-Path $PSScriptRoot 'src') -Recurse -Filter '*.java' |
    ForEach-Object FullName)
$channel = if ($Store) { 'store-src' } else { 'sideload-src' }
$javaSources += @(Get-ChildItem -LiteralPath (Join-Path $PSScriptRoot $channel) -Recurse -Filter '*.java' |
    ForEach-Object FullName)
$javaSources += @(Get-ChildItem -LiteralPath $sdlJava -Filter '*.java' | ForEach-Object FullName)
Invoke-BuildTool $javac (@('--release', '8', '-classpath', $androidJar, '-d', $classes) + $javaSources)
$classFiles = @(Get-ChildItem -LiteralPath $classes -Recurse -Filter '*.class' | ForEach-Object FullName)
$minimumSdk = if ($Store -and $StandaloneVr) { '29' } else { '26' }
Invoke-BuildTool $d8 (@('--min-api', $minimumSdk, '--lib', $androidJar, '--output', $dex) + $classFiles)
Invoke-BuildTool $aapt2 @('compile', '--dir', (Join-Path $PSScriptRoot 'res'), '-o', $resources)
Invoke-BuildTool $aapt2 @(
    'link', '-o', $baseApk, '--manifest', $manifest, '-I', $androidJar, $resources
)

$vmLibrary = Join-Path $runtimeBuild 'libzsharp_android_vm.so'
$symbols = & $nm --defined-only $vmLibrary
if ($LASTEXITCODE -ne 0) { throw 'Could not inspect player symbols' }
if ($symbols -match ' (zsharp_project_parse_file|zsharp_package_create)$') {
    throw 'Compiler code was linked into the player.'
}
$exports = & $nm --dynamic --defined-only $vmLibrary
if ($LASTEXITCODE -ne 0 -or -not ($exports -match ' SDL_main$')) {
    throw 'The SDL entry point is missing from the player.'
}
# Mod feeds use the parser internally to validate data-only submissions.
if ($exports -match ' (zsharp_parse_source|zsharp_parse_source_with_syntax|zsharp_parse_source_with_function_cache)$') {
    throw 'The player exports compiler entry points.'
}
foreach ($library in @($vmLibrary, (Join-Path $runtimeBuild '_deps\sdl3-build\libSDL3.so'))) {
    $stagedLibrary = Join-Path $apkLibraries (Split-Path -Leaf $library)
    Copy-Item -LiteralPath $library -Destination $stagedLibrary -Force
    Invoke-BuildTool $strip @('--strip-unneeded', $stagedLibrary)
}
Copy-Item -LiteralPath (Join-Path $repositoryRoot 'LICENSE') -Destination (Join-Path $licenses 'ZSharp.txt') -Force
Copy-Item -LiteralPath (Join-Path $sdl 'LICENSE.txt') -Destination (Join-Path $licenses 'SDL.txt') -Force
Copy-Item -LiteralPath (Join-Path $runtimeBuild '_deps\quickjs-src\LICENSE') -Destination (Join-Path $licenses 'QuickJS.txt') -Force
Copy-Item -LiteralPath (Join-Path $runtimeBuild 'licenses\MbedTLS.txt') -Destination (Join-Path $licenses 'MbedTLS.txt') -Force
Copy-Item -LiteralPath (Join-Path $runtimeBuild '_deps\lua-src\doc\readme.html') -Destination (Join-Path $licenses 'Lua.html') -Force
Copy-Item -LiteralPath (Join-Path $runtimeBuild '_deps\ufbx-src\LICENSE') -Destination (Join-Path $licenses 'ufbx.txt') -Force
Copy-Item -LiteralPath (Join-Path $ndk 'NOTICE.toolchain') -Destination (Join-Path $licenses 'AndroidToolchain.txt') -Force
if ($StandaloneVr) {
    Copy-Item -LiteralPath (Join-Path $runtimeBuild '_deps\openxrsdk-src\LICENSE') -Destination (Join-Path $licenses 'OpenXR.txt') -Force
}

# Store and align native libraries for direct mapping on 4 KB and 16 KB devices.
Invoke-BuildTool $jar @(
    '--update', '--file', $baseApk, '--no-compress',
    '-C', $dex, 'classes.dex', '-C', $staging, 'lib', '-C', $staging, 'assets'
)
Invoke-BuildTool $zipalign @('-P', '16', '-f', '4', $baseApk, $alignedApk)
if (-not (Test-Path -LiteralPath $keystore)) {
    Invoke-BuildTool $keytool @(
        '-genkeypair', '-keystore', $keystore, '-alias', 'androiddebugkey',
        '-storepass', 'android', '-keypass', 'android', '-keyalg', 'RSA', '-keysize', '2048',
        '-validity', '10000', '-dname', 'CN=ZSharp Android Development,O=ZombieOS,C=US'
    )
}
Invoke-BuildTool $apksigner @(
    'sign', '--ks', $keystore, '--ks-key-alias', 'androiddebugkey',
    '--ks-pass', 'pass:android', '--key-pass', 'pass:android', '--out', $outputApk, $alignedApk
)
Invoke-BuildTool $apksigner @('verify', '--verbose', $outputApk)
Invoke-BuildTool $zipalign @('-P', '16', '-c', '4', $outputApk)
Write-Output "Built development APK: $outputApk"
