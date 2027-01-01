param(
    [string]$SdkRoot = $env:ANDROID_HOME,
    [string]$BuildRoot,
    [string]$JavaHome = $env:JAVA_HOME,
    [string]$KotlinHome = $env:KOTLIN_HOME,
    [string]$R8Jar,
    [string]$NativeBuild,
    [string]$NdkRoot,
    [string]$NdkVersion = '30.0.16248370',
    [string]$CmakeVersion = '3.31.6',
    [switch]$StandaloneVr,
    [switch]$Store,
    [switch]$Bundle,
    [string]$Bundletool = $env:BUNDLETOOL_JAR,
    [string]$PlayCache,
    [switch]$Gen2Preview,
    [ValidateRange(1, 2100000000)] [int]$VersionCode,
    [ValidatePattern('^[0-9]+(?:\.[0-9]+){1,3}(?:-beta[1-9][0-9]*)?$')] [string]$VersionName,
    [ValidateRange(1, 64)] [int]$Jobs = 4
)

$ErrorActionPreference = 'Stop'
$repositoryRoot = Split-Path -Parent $PSScriptRoot
$androidRoot = Join-Path $repositoryRoot 'mobile\android'
$shared = Join-Path $androidRoot 'shared\src'
if ($Bundle) {
    if ($StandaloneVr) { throw 'Android App Bundles are only available for the phone player.' }
    if (!$Bundletool -or !(Test-Path -LiteralPath $Bundletool -PathType Leaf)) {
        throw 'Set BUNDLETOOL_JAR or pass -Bundletool with the bundletool-all JAR path.'
    }
    $Store = $true
}
$play = $Store -and !$StandaloneVr
$edition = if ($play) { 'mobile\player' } elseif ($Store) { 'vr' } else { 'mobile\development' }
$playerRoot = Join-Path $androidRoot $edition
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
    $buildVariant += '-gen2-preview'
    $apkName = $apkName.Replace('.apk', '-Gen2-Preview.apk')
}
$manifestTemplate = if ($StandaloneVr) {
    Join-Path $repositoryRoot 'mobile\android\vr\AndroidManifest.xml'
} else {
    Join-Path $playerRoot 'AndroidManifest.xml'
}
if (-not $BuildRoot) { $BuildRoot = Join-Path $repositoryRoot "build-android-$variant" }
$BuildRoot = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($BuildRoot)
if (!$PlayCache) { $PlayCache = Join-Path $BuildRoot 'play-cache' }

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

$ndk = if ($NdkRoot) { (Resolve-Path -LiteralPath $NdkRoot).Path } else { Join-Path $SdkRoot "ndk\$NdkVersion" }
$llvmTools = Join-Path $ndk 'toolchains\llvm\prebuilt\windows-x86_64\bin'
$strip = Resolve-Tool (Join-Path $llvmTools 'llvm-strip.exe')
$nm = Resolve-Tool (Join-Path $llvmTools 'llvm-nm.exe')
$compileSdk = if ($Store -and -not $StandaloneVr) { '36' } else { '35' }
if ($compileSdk -eq '35' -and (!(Test-Path "$SdkRoot\platforms\android-35\android.jar") -or
    !(Test-Path "$SdkRoot\build-tools\35.0.0\d8.bat"))) { $compileSdk = '36' }
$buildTools = Join-Path $SdkRoot "build-tools\$compileSdk.0.0"
$aapt2 = Resolve-Tool (Join-Path $buildTools 'aapt2.exe')
if (!$Bundle) {
    $zipalign = Resolve-Tool (Join-Path $buildTools 'zipalign.exe')
    $apksigner = Resolve-Tool (Join-Path $buildTools 'apksigner.bat')
}
$androidJar = Resolve-Tool (Join-Path $SdkRoot "platforms\android-$compileSdk\android.jar")

if ($JavaHome) {
    $env:JAVA_HOME = (Resolve-Path -LiteralPath $JavaHome).Path
    $java = Resolve-Tool (Join-Path $env:JAVA_HOME 'bin\java.exe')
    $javac = Resolve-Tool (Join-Path $env:JAVA_HOME 'bin\javac.exe')
    $jar = Resolve-Tool (Join-Path $env:JAVA_HOME 'bin\jar.exe')
    if (!$Bundle) { $keytool = Resolve-Tool (Join-Path $env:JAVA_HOME 'bin\keytool.exe') }
} else {
    $java = Resolve-Tool '' 'java.exe'
    $javac = Resolve-Tool '' 'javac.exe'
    $jar = Resolve-Tool '' 'jar.exe'
    if (!$Bundle) { $keytool = Resolve-Tool '' 'keytool.exe' }
}

if (!$KotlinHome) {
    $KotlinHome = Split-Path -Parent (Split-Path -Parent (Resolve-Tool '' 'kotlinc.bat'))
}
$kotlinc = Resolve-Tool (Join-Path $KotlinHome 'bin\kotlinc.bat')
$stdlib = Resolve-Tool (Join-Path $KotlinHome 'lib\kotlin-stdlib.jar')
# The d8.bat in build-tools 36 predates Kotlin 2.4. Newer D8 also ships
# inside the Android SDK command-line tools, in lib/r8.jar.
$dexTools = if ($R8Jar) {
    Resolve-Tool $R8Jar
} else {
    Join-Path $buildTools 'lib\d8.jar'
    Get-ChildItem -LiteralPath (Join-Path $SdkRoot 'cmdline-tools') -Directory -ErrorAction SilentlyContinue |
        ForEach-Object { Join-Path $_.FullName 'lib\r8.jar' }
}
$d8 = foreach ($candidate in $dexTools) {
    if (!(Test-Path -LiteralPath $candidate -PathType Leaf)) { continue }
    $version = & $java -cp $candidate com.android.tools.r8.D8 --version
    if (!$LASTEXITCODE -and "$version" -match '^D8 (\d+\.\d+\.\d+)' -and [version]$Matches[1] -ge [version]'9.1.29') {
        Write-Host "Using D8 $($Matches[1])"
        $candidate
        break
    }
}
if (!$d8) { throw 'D8 9.1.29 or later required. Install Android command-line tools 21.0 or supply -R8Jar.' }
$runtimeBuild = Join-Path $BuildRoot "$buildVariant-native"
$apkBuild = Join-Path $BuildRoot "$buildVariant-apk"
$playerJar = Join-Path $apkBuild 'player.jar'
$sdlJar = Join-Path $apkBuild 'sdl.jar'
$dex = Join-Path $apkBuild 'dex'
$staging = Join-Path $apkBuild 'staging'
$apkLibraries = Join-Path $staging 'lib\arm64-v8a'
$licenses = Join-Path $staging 'assets\licenses'
$baseApk = Join-Path $apkBuild 'base.apk'
$manifest = Join-Path $apkBuild 'AndroidManifest.xml'
$resources = Join-Path $apkBuild 'resources.zip'
$alignedApk = Join-Path $apkBuild 'aligned.apk'
$outputApk = Join-Path $BuildRoot $apkName
$outputBundle = Join-Path $BuildRoot ($apkName.Replace('-Store-Test', '').Replace('.apk', '-unsigned.aab'))
$keystore = Join-Path $BuildRoot "$variant-debug.keystore"
New-Item -ItemType Directory -Force -Path $BuildRoot,$dex,$apkLibraries,$licenses | Out-Null
# The manifest templates own the defaults. Forward only explicit build overrides.
$versionOverrides = @{}
foreach ($parameter in 'VersionCode', 'VersionName') {
    if ($PSBoundParameters.ContainsKey($parameter)) { $versionOverrides[$parameter] = $PSBoundParameters[$parameter] }
}
& (Join-Path $PSScriptRoot 'configure-android-manifest.ps1') -Source $manifestTemplate -Destination $manifest `
    @versionOverrides -Store:$Store

$openXr = if ($StandaloneVr) { 'ON' } else { 'OFF' }
if ($NativeBuild) {
    # A previously built CMake tree can be shared between the two distribution channels.
    $runtimeBuild = (Resolve-Path -LiteralPath $NativeBuild).Path
    $cache = Get-Content -LiteralPath (Join-Path $runtimeBuild 'CMakeCache.txt')
    if (!($cache -match "^ZSHARP_ANDROID_OPENXR:BOOL=$openXr$") -or
        !($cache -match '^ANDROID_ABI:[^=]+=arm64-v8a$')) {
        throw 'The native CMake build does not match the selected ARM64 player.'
    }
} else {
    $toolchain = Resolve-Tool (Join-Path $ndk 'build\cmake\android.toolchain.cmake')
    $cmake = Resolve-Tool (Join-Path $SdkRoot "cmake\$CmakeVersion\bin\cmake.exe") 'cmake.exe'
    $ninja = Resolve-Tool (Join-Path $SdkRoot "cmake\$CmakeVersion\bin\ninja.exe") 'ninja.exe'
    Invoke-BuildTool $cmake @(
        '-S', $repositoryRoot, '-B', $runtimeBuild, '-G', 'Ninja',
        "-DCMAKE_MAKE_PROGRAM=$ninja", "-DCMAKE_TOOLCHAIN_FILE=$toolchain",
        '-DCMAKE_BUILD_TYPE=Release', '-DANDROID_ABI=arm64-v8a',
        '-DANDROID_PLATFORM=android-26', '-DANDROID_STL=c++_static',
        '-DANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=ON',
        '-DZSHARP_BUILD_GAME_RUNTIME=ON', "-DZSHARP_ANDROID_OPENXR=$openXr",
        '-DZSHARP_GEN2_PREVIEW=ON', '-DBUILD_TESTING=OFF'
    )
    Invoke-BuildTool $cmake @('--build', $runtimeBuild, '--target', 'zsharp_android_vm', '--parallel', "$Jobs")
}

$sdl = Join-Path $runtimeBuild '_deps\sdl3-src'
$channelSources = Join-Path $playerRoot 'src'
$sources = @((Join-Path $shared 'kotlin'), $channelSources)
$resources = @($resources)
Invoke-BuildTool $aapt2 @('compile', '--dir', (Join-Path $shared 'res'), '-o', $resources[0])
$playJars = @()
if ($play) {
    $playInputs = & (Join-Path $PSScriptRoot 'prepare-android-play.ps1') -Cache $PlayCache -Build $apkBuild -Aapt2 $aapt2 -Jar $jar
    $playJars = $playInputs.Jars
    $resources += $playInputs.Resources
}
# Only SDL's upstream bindings and generated resource IDs require javac. Keep their output separate
# so old Java player classes can never enter a Kotlin rebuild.
$sdlJava = Join-Path $sdl 'android-project\app\src\main\java\org\libsdl\app'
$bindings = @(Get-ChildItem -LiteralPath $sdlJava -Filter '*.java' | ForEach-Object FullName)
$classes = Join-Path $apkBuild ('sdl-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $classes | Out-Null
try {
    $link = @('link', '-o', $baseApk, '--manifest', $manifest, '-I', $androidJar)
    if ($play) {
        # Generate R.java for the Google AARs too. Their resources and the
        # manifest entries they reference are included only in the phone Player.
        $link += '--java', $classes, '--extra-packages', 'com.google.android.gms.common:com.google.android.play.corecommon'
    }
    Invoke-BuildTool $aapt2 ($link + $resources)
    $bindings += @(Get-ChildItem -LiteralPath $classes -Filter 'R.java' -Recurse | ForEach-Object FullName)
    Invoke-BuildTool $javac (@('--release', '8', '-encoding', 'UTF-8', '-classpath', $androidJar, '-d', $classes) + $bindings)
    Invoke-BuildTool $jar @('--create', '--file', $sdlJar, '-C', $classes, '.')
} finally {
    $resolved = (Resolve-Path -LiteralPath $classes).Path
    if ((Split-Path $resolved -Parent) -eq $apkBuild -and (Split-Path $resolved -Leaf) -match '^sdl-[0-9a-f]{32}$') {
        Remove-Item -Recurse -Force -LiteralPath $resolved
    }
}
$classpath = (@($androidJar, $sdlJar) + $playJars) -join ';'
Invoke-BuildTool $kotlinc (@('-jvm-target', '1.8', '-no-jdk', '-classpath', $classpath, '-d', $playerJar) + $sources)
$minimumSdk = if ($Store -and $StandaloneVr) { '29' } else { '26' }
$compiler = if ($play) { 'com.android.tools.r8.R8' } else { 'com.android.tools.r8.D8' }
$arguments = @('-cp', $d8, $compiler, '--release', '--min-api', $minimumSdk, '--lib', $androidJar, '--output', $dex)
if ($play) {
    $arguments += '--no-data-resources', '--pg-conf', $playInputs.Rules
}
Invoke-BuildTool $java ($arguments + @($sdlJar, $playerJar, $stdlib) + $playJars)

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
if (!($exports -match ' Java_com_zombieos_zsharp_mobile_MainActivity_installGameAddon$')) {
    throw 'Rebuild the Android native runtime for the current Kotlin package.'
}
if (!$StandaloneVr -and !($exports -match ' Java_com_zombieos_zsharp_mobile_SourceMetadata_parse$')) {
    throw 'Rebuild the phone runtime with source package playback before packaging the player.'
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
foreach ($notice in 'LICENSE.txt','NOTICE.txt','third_party\boost_LICENSE.txt','third_party\guava_license.txt',
    'third_party\gwt_license.txt','third_party\threetenbp_license.txt') {
    $file = 'Kotlin-' + (Split-Path $notice -Leaf)
    Copy-Item -LiteralPath (Join-Path $KotlinHome "license\$notice") -Destination (Join-Path $licenses $file) -Force
}
Copy-Item -LiteralPath (Join-Path $runtimeBuild '_deps\quickjs-src\LICENSE') -Destination (Join-Path $licenses 'QuickJS.txt') -Force
Copy-Item -LiteralPath (Join-Path $runtimeBuild 'licenses\MbedTLS.txt') -Destination (Join-Path $licenses 'MbedTLS.txt') -Force
Copy-Item -LiteralPath (Join-Path $runtimeBuild '_deps\lua-src\doc\readme.html') -Destination (Join-Path $licenses 'Lua.html') -Force
Copy-Item -LiteralPath (Join-Path $runtimeBuild '_deps\ufbx-src\LICENSE') -Destination (Join-Path $licenses 'ufbx.txt') -Force
Copy-Item -LiteralPath (Join-Path $ndk 'NOTICE.toolchain') -Destination (Join-Path $licenses 'AndroidToolchain.txt') -Force
if ($StandaloneVr) {
    Copy-Item -LiteralPath (Join-Path $runtimeBuild '_deps\openxrsdk-src\LICENSE') -Destination (Join-Path $licenses 'OpenXR.txt') -Force
}

if ($Bundle) {
    $bundleArgs = @{
        Java = $java; Bundletool = $Bundletool; Aapt2 = $aapt2; AndroidJar = $androidJar
        Manifest = $manifest; Resources = $resources; Dex = $dex; Staging = $staging; Output = $outputBundle
    }
    & (Join-Path $PSScriptRoot 'assemble-android-bundle.ps1') @bundleArgs
    return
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
