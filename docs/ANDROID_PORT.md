# Z# Android players

Use the Generation 2 desktop CLI to package a Z# app or game. By default, the CLI includes bytecode for each script module.

```powershell
zsharp package app path/to/project MyApp
zsharp package game path/to/project MyGame
```

Both phone editions also open source packages. Add `--unbytecode` and choose the resulting `-unbytecoded.zapp` or `-unbytecoded.zgame` file on the phone.

```powershell
zsharp package app path/to/project MyApp --target Android --unbytecode
zsharp package game path/to/project MyGame --target Android --unbytecode
```

Keep the `.zapp` or `.zgame` extension. The player checks the Z# archive format, paths and file checksums, reads `project.zsettings` from the root and parses Z# scripts in memory at launch. Loose scripts and ordinary ZIP files aren't supported. Quest still requires bytecode.

Choose an edition for your device.

| Edition | Application ID | What it opens |
| --- | --- | --- |
| [Z# Development](../mobile/android/mobile/development/) | `com.zombieos.zsharp.player` | Local packages, including unpublished test builds |
| [Z# Player](../mobile/android/mobile/player/) | `com.zombieos.zsharp.mobile` | Store-verified packages with a separate `SIGNED` or `SIGNED.bin` file |
| [Standalone VR](../mobile/android/vr/) | `com.zombieos.zsharp.vrplayer` | Local packages on Quest |

In Development or Quest, choose **Open package**. On a device without a document picker, copy the package to the local folder shown by the player, then open the picker again.

In the phone Player, choose **Verify and open package**. Select the archive and its [verification file](../mobile/android/mobile/player/README.md) together or follow the prompt for a second file. Android may save `SIGNED` as `SIGNED.bin`. Either name works. Verification needs an internet connection and downloads one full copy from the store for comparison. The Player saves the verified archive privately after a successful session. It checks its hash again before offline playback, including from shortcuts. A missing receipt or changed archive requires a new import. Development and Player have separate libraries.

The verification file can point to a `/projects.html` listing or a `/project` download on `shop.zombieos.com`. Three- and four-part versions are supported. A listing must match the current published release and include Android among its supported platforms. The Player verifies the exact published archive in either format.

All editions check each file's SHA-256 digest before running app or game bytecode through ZVM. The phone Player also rejects Android and JVM executables in the selected payload.

Use the same picker to install compiled `.zdlc` and `.zmod` files. The player verifies the archive and saves it privately for its target game. Open that game separately. Its `DLC.installed()`, `DLC.readText()`, and `Mod.run()` calls use the saved archives.

The phone player uses SDL and touch input for apps and games, with Vulkan for games. The headset player uses OpenXR. Apps appear on a floating panel for controller input. Use the trigger to select a control, and B/Y or Back to exit. Enable `Android: true:` for phone packages and `XR: true:` for headset packages in an explicit `AllowedDevices` block.

The player saves a copy of successfully opened packages in **Library**. On supported launchers, select a package in **Library**, then choose **Pin to home screen** or **Update shortcut**. Sideloaded builds also offer a shortcut on first import and refresh existing shortcut labels. Store builds change shortcuts only when you request it.

Source packages cannot run foreign-language modules. Desktop executables and desktop system APIs are unavailable. Package files are extracted into temporary app storage for the session, including any files written inside that directory.

## Build the development APKs

Use Windows, JDK 17, the Kotlin/JVM command-line compiler (tested with 2.4.10), Android SDK platform 36 with build-tools 36.0.0, NDK r30 (30.0.16248370), and CMake 3.31.6 with Ninja. The development and Quest profiles also support SDK 35 with build-tools 35.0.0. Set `ANDROID_HOME`, `JAVA_HOME` and `KOTLIN_HOME` or pass `-SdkRoot`, `-JavaHome` and `-KotlinHome`. The Kotlin directory must contain `bin/kotlinc.bat`, `lib/kotlin-stdlib.jar` and the distribution licenses. Run these commands from the repository root.

```powershell
.\commands\build-android.ps1
.\commands\build-android.ps1 -StandaloneVr
```

The APKs are in the repository's `build-android-player` and `build-android-vr-player` directories. Each uses a local debug key. The VR APK has a separate application ID and requires an Android ARM64 OpenXR headset with OpenGL ES. The mobile APK requires an Android ARM64 device with Vulkan.

The build uses D8 9.1.29 or newer to read Kotlin 2.4 metadata. It looks in the SDK build tools and command-line tools (tested with 21.0). Use `-R8Jar` to select another compatible local JAR. See [Android's Kotlin compatibility table](https://developer.android.com/build/kotlin-support).

The [shared Kotlin sources](../mobile/android/shared/src/) build against SDL's upstream Java bindings. The [Quest project](../mobile/android/vr/) adds its own manifest and OpenXR renderer. To reuse a matching ARM64 CMake build for another distribution channel, pass `-NativeBuild` with its directory. Rebuild after native source changes. The build checks the JNI entry point for the current Kotlin package.

## Build a local Android App Bundle

The phone Player requires SDK and build-tools 36. Use [bundletool](https://developer.android.com/tools/bundletool) to assemble and validate an unsigned AAB. Set `BUNDLETOOL_JAR` to the local bundletool-all JAR (tested with 1.17.2), or pass its path with `-Bundletool`.

```powershell
./commands/build-android.ps1 -Bundle
```

The result is `build-android-player-store/ZSharp-Android-Player-unsigned.aab`. The build includes ARM64 libraries with 16 KiB page alignment. Only this bundle and the phone `-Store` test APK use R8 and the [Play update library](https://developer.android.com/guide/playcore/in-app-updates/kotlin-java). The build downloads four version-pinned AARs from Google Maven and checks SHA-256 before use. Pass `-PlayCache` to reuse a local cache.

Use `-Store` without `-Bundle` for a local test APK. Use `-StandaloneVr -Store` to check the separate Quest profile. Neither store profile includes the APK installer. Quest currently has its own local package picker and does not implement the phone verification protocol.

## Local checks

Run `./commands/test-android.ps1` from PowerShell on Windows with `ANDROID_HOME` set to check the manifests and run the package and library tests. Supply bytecode archives in `-PhonePackages` or `-QuestPackages` and phone source archives in `-SourcePackages`. To include catalog verification and the updater's local HTTP tests, pass `-AndroidJsonClasspath` with a JAR or class directory containing the AOSP implementations of `android.util.JsonReader` and its dependencies. The Android SDK's stub JAR cannot run these tests.

## Player updates

Sideloaded builds check for a new player version when the launcher opens. **Check for updates** runs the check again. The player verifies the download's size, SHA-256, package ID, version, and signing certificate before asking Android to install it. Android may ask for permission to install updates from the player. A headset without a system installer needs a manual APK update.

Keep the signing key for each sideloaded player. Increase `-VersionCode` on every release and rebuild with the same key. This updater updates the installed player. Saved `.zapp` and `.zgame` files keep the versions imported into Library.

After signing the APKs, stage a release feed with the same AAPT2 used for the build.

```powershell
.\commands\stage-android-updates.ps1 `
    -AndroidApk .\build-android-player\ZSharp-Android-Player.apk `
    -QuestApk .\build-android-vr-player\ZSharp-Standalone-VR-Player.apk `
    -OutputDirectory .\build-android-updates `
    -Aapt2 (Join-Path $env:ANDROID_HOME 'build-tools\36.0.0\aapt2.exe')
```

The command writes the payloads under `android/releases/<versionCode>/` and the feed at `android/players.json`. When publishing a release, upload and verify both APKs at their versioned HTTPS locations before replacing the feed on `downloads.zsharp.zombieos.com`.

The phone Player checks Google Play when the launcher resumes. It shows **Update in Google Play** when Play offers a newer version code for the installed app. Optional **Google Play update alerts** requests notification access on Android 13 and later. Android schedules background checks roughly every 12 hours when connected. Each new available version can trigger one notification. An update to the development feed alone cannot trigger one. Google Play handles installation according to the user's [auto-update settings](https://support.google.com/googleplay/answer/113412?hl=en).

Before release, install both APKs on physical devices and test an app and a game with multiple script modules. Verify launch, callbacks, touch or controller input, library and home-screen shortcuts, and handling incompatible or corrupt packages.
