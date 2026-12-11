# Android player build

Run `build.ps1` from PowerShell to build the phone development APK. Pass `-StandaloneVr` to build the headset APK. Both players open bytecoded `.zapp` and `.zgame` packages made with the current desktop Generation 2 CLI.

Add `-Gen2Preview` to build the 2.0.0.0 preview for either device. The APK filename ends in `-Gen2-Preview.apk` and uses the same app ID and development signing key as that device's regular build. The preview defaults to Android version code `4` and version name `2.0.0.0`.

See the [Android player guide](../../ANDROID_PORT.md) for toolchain versions, output locations, and device checks.
