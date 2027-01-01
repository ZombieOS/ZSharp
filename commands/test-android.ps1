param(
    [string]$KotlinHome = $env:KOTLIN_HOME,
    [string]$JavaHome = $env:JAVA_HOME,
    [string]$AndroidJsonClasspath = $env:ZSHARP_ANDROID_JSON_CLASSPATH,
    [string[]]$PhonePackages = @(),
    [string[]]$QuestPackages = @(),
    [string[]]$SourcePackages = @()
)

$ErrorActionPreference = 'Stop'
& (Join-Path $PSScriptRoot 'test-android-manifest.ps1')
$root = Join-Path (Split-Path -Parent $PSScriptRoot) 'mobile/android'
$tests = Join-Path (Split-Path -Parent $PSScriptRoot) 'tests/android/player'
$namespace = 'com.zombieos.zsharp.mobile'
$folder = $namespace.Replace('.', '/')
$compiler = if ($KotlinHome) { Join-Path $KotlinHome 'bin/kotlinc.bat' } else { 'kotlinc.bat' }
if ($JavaHome) { $env:JAVA_HOME = $JavaHome }
$java = if ($JavaHome) { Join-Path $JavaHome 'bin/java.exe' } else { 'java.exe' }
$sources = @(
    "$root/shared/src/kotlin/$folder/PlayerPackage.kt"
    "$root/shared/src/kotlin/$folder/PlayerLibrary.kt"
    "$root/shared/src/kotlin/$folder/PackageVerification.kt"
    "$root/shared/src/kotlin/$folder/SourceArchive.kt"
    "$root/shared/src/kotlin/$folder/SourceMetadata.kt"
    "$root/mobile/player/src/$folder/PlayNotificationPolicy.kt"
    "$root/mobile/player/src/$folder/StoreVerification.kt"
    "$root/mobile/player/src/$folder/StoreCatalog.kt"
    "$tests/PlayerPackageTests.kt"
    "$tests/SourceArchiveTests.kt"
    "$tests/StoreVerificationTests.kt"
    "$tests/PlayNotificationTests.kt"
)
$options = @('-jvm-target', '1.8', '-include-runtime')
if ($AndroidJsonClasspath) {
    $sources += "$root/mobile/development/src/$folder/PlayerUpdate.kt", "$tests/PlayerUpdateTests.kt"
    $options += '-classpath', $AndroidJsonClasspath
} else {
    # The SDK stubs suffice to compile the parser, but cannot run Android's JsonReader.
    $sdk = if ($env:ANDROID_HOME) { $env:ANDROID_HOME } else { $env:ANDROID_SDK_ROOT }
    $stub = Get-ChildItem -Path "$sdk/platforms/android-*/android.jar" -ErrorAction SilentlyContinue |
        Sort-Object FullName -Descending | Select-Object -First 1
    if (!$stub) { throw 'Set ANDROID_HOME or pass -AndroidJsonClasspath to compile the store catalog parser.' }
    $options += '-classpath', $stub.FullName
}
$jar = Join-Path ([IO.Path]::GetTempPath()) ("zsharp-android-" + [guid]::NewGuid().ToString('N') + '.jar')
try {
    & $compiler @options -d $jar @sources
    if ($LASTEXITCODE) { throw 'Could not compile the Kotlin player tests.' }
    $samples = @($PhonePackages)
    foreach ($file in $QuestPackages) { $samples += "--quest=$file" }
    & $java -cp $jar "$namespace.PlayerPackageTests" @samples
    if ($LASTEXITCODE) { throw 'Player package tests failed.' }
    & $java -cp $jar "$namespace.SourceArchiveTests" @SourcePackages
    if ($LASTEXITCODE) { throw 'Source package tests failed.' }
    & $java -cp $jar "$namespace.PlayNotificationTests"
    if ($LASTEXITCODE) { throw 'Play notification tests failed.' }
    if ($AndroidJsonClasspath) {
        & $java -cp "$jar;$AndroidJsonClasspath" "$namespace.StoreVerificationTests" --catalog
    } else {
        & $java -cp $jar "$namespace.StoreVerificationTests"
    }
    if ($LASTEXITCODE) { throw 'Store verification tests failed.' }
    if ($AndroidJsonClasspath) {
        & $java -cp "$jar;$AndroidJsonClasspath" "$namespace.PlayerUpdateTests"
        if ($LASTEXITCODE) { throw 'Player update tests failed.' }
    } else {
        Write-Warning 'Skipped catalog and updater tests. Pass -AndroidJsonClasspath with the compiled AOSP JsonReader classes.'
    }
} finally {
    if (Test-Path -LiteralPath $jar) { Remove-Item -LiteralPath $jar }
}
