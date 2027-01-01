# Repository commands

Run these scripts from the repository root. The Android and browser builds use PowerShell. The robotics shell scripts run on Linux.

| Task | Command or guide |
| --- | --- |
| Build the Android development APK | [build-android.ps1](build-android.ps1) |
| Build the unsigned phone Player bundle | `./commands/build-android.ps1 -Bundle -Bundletool <path-to-bundletool.jar>` |
| Prepare Play dependencies and assemble the AAB | [prepare-android-play.ps1](prepare-android-play.ps1) and [assemble-android-bundle.ps1](assemble-android-bundle.ps1) run from the build script |
| Build the Quest player | `./commands/build-android.ps1 -StandaloneVr` |
| Check phone and headset manifests | [test-android-manifest.ps1](test-android-manifest.ps1) |
| Test Kotlin package handling and updates | [test-android.ps1](test-android.ps1) |
| Configure a player manifest | [configure-android-manifest.ps1](configure-android-manifest.ps1) |
| Stage a local update feed | [stage-android-updates.ps1](stage-android-updates.ps1) |
| Build bZVM | [build-browser.ps1](build-browser.ps1) and [browser guide](../browser/README.md) |
| Build desktop installers | [build-installers.ps1](build-installers.ps1) and [local launchers](build-local-installer-launchers.ps1) |
| Prepare SDK runtimes | [Embedded runtimes](build-embedded-runtimes.ps1), [native staging](stage-native-runtime.ps1), [interop archive](build-interop-archive.ps1) |
| Compare a RYPE build | [stage-rype.ps1](stage-rype.ps1) and [comparison guide](../native/rype/README.md) |
| Build the robotics player | [emit-robotics.ps1](emit-robotics.ps1), [build-robotics.sh](build-robotics.sh), [package-robotics.sh](package-robotics.sh) |
| Publish a language release | [publish.ps1](publish.ps1) |

The [robotics package](../native/robotics/BUILD.md) includes [install-robotics.sh](install-robotics.sh) as `install.sh`. Run that copy inside the extracted package on the Pi.
