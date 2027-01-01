# Z# Development

Run `./commands/build-android.ps1` from the repository root to build the Android phone development APK. The existing `com.zombieos.zsharp.player` app ID keeps the development library separate from [Z# Player](../player/README.md). The two apps can coexist.

Use **Open package** to load a local `.zapp` or `.zgame` without a store connection or a `SIGNED` file. Both bytecode and source packages created with `--unbytecode` work. Keep the package extension so the player can identify the project type. Mods and DLC still require compiled packages. Only open packages from developers you trust.

This edition retains the development APK updater, also used by sideloaded Quest builds. The app asks Android for confirmation before installing updates.

See the [Android guide](../../../../docs/ANDROID_PORT.md) for toolchain versions, output locations and device checks.
