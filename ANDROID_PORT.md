# Z# Android players

Use the current Generation 2 desktop CLI to package a Z# app or game. Rebuild older packages with this CLI to include bytecode for every script module.

```powershell
zsharp package app path/to/project MyApp
zsharp package game path/to/project MyGame
```

On your phone or headset, open the player and choose **Open package**. The player checks each file's SHA-256 digest and runs the bytecode for an app or game through ZVM. On a device without a system document picker, copy the package to the local folder shown by the player, then open the picker again.

Use the same picker to install compiled `.zdlc` and `.zmod` files. The player verifies the archive and saves it privately for its target game. Open that game separately. Its `DLC.installed()`, `DLC.readText()`, and `Mod.run()` calls use the saved archives.

The phone player uses SDL and touch input for apps and games, with Vulkan for games. The headset player uses OpenXR. Apps appear on a floating panel for controller input. Use the trigger to select a control, and B/Y or Back to exit. Enable `Android: true:` for phone packages and `XR: true:` for headset packages in an explicit `AllowedDevices` block.

The player saves a copy of successfully opened packages in **Library**. When the launcher supports pinning, Android asks whether to add a package shortcut to the home screen. You can also choose **Pin to home screen** from the Library entry. On launchers without pinning, open saved packages directly from Library.

Source ZIP packages, desktop executables, foreign-language calls, and desktop system APIs are unavailable. Package files are extracted into temporary app storage for the session, including any files written inside that directory.

## Build the development APKs

Use Windows with a JDK, Android SDK platform 35 and build-tools 35.0.0, NDK r30 (30.0.16248370), and CMake 3.31.6 with Ninja. Set `ANDROID_HOME` or pass `-SdkRoot` to the build script. A JDK on PATH works, or set `JAVA_HOME` or pass `-JavaHome`.

```powershell
.\android\port-test\build.ps1
.\android\port-test\build.ps1 -StandaloneVr
```

The APKs are in the repository's `build-android-player` and `build-android-vr-player` directories. Each uses a local debug key. The VR APK has a separate application ID and requires an Android ARM64 OpenXR headset with OpenGL ES. The mobile APK requires an Android ARM64 device with Vulkan.

## Player updates

Sideloaded builds check for a new player version when the launcher opens. **Check for updates** runs the check again. The player verifies the download's size, SHA-256, package ID, version, and signing certificate before asking Android to install it. Android may ask for permission to install updates from the player. A headset without a system installer needs a manual APK update.

Keep the signing key for each sideloaded player. Increase `-VersionCode` on every release and rebuild with the same key. This updater updates the installed player. Saved `.zapp` and `.zgame` files keep the versions imported into Library.

After signing the APKs, stage a release feed with the same AAPT2 used for the build.

```powershell
.\android\port-test\stage-updates.ps1 `
    -AndroidApk .\build-android-player\ZSharp-Android-Player.apk `
    -QuestApk .\build-android-vr-player\ZSharp-Standalone-VR-Player.apk `
    -OutputDirectory .\build-android-updates `
    -Aapt2 (Join-Path $env:ANDROID_HOME 'build-tools\35.0.0\aapt2.exe')
```

The command writes the payloads under `android/releases/<versionCode>/` and the feed at `android/players.json`. When publishing a release, upload and verify both APKs at their versioned HTTPS locations before replacing the feed on `downloads.zsharp.zombieos.com`.

Use `build.ps1 -Store` to test the phone build without the sideload updater, or use `-Store -StandaloneVr` for the Quest store build configuration. The phone profile uses SDK and build-tools 36. These debug-signed APKs are for verifying the build profiles. Store submission still needs release signing and a Play App Bundle for the phone app. Google Play or the Meta Horizon Store distributes updates for its own installs.

Before release, install both APKs on physical devices and test an app and a game with multiple script modules. Verify launch, callbacks, touch or controller input, library and home-screen shortcuts, and handling incompatible or corrupt packages.
