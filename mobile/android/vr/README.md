# Standalone VR player

The arm64 Android build uses the headset’s OpenXR runtime. It renders the Z#
game in stereo on the headset and reads head tracking, controllers, haptics,
and world-space buttons. The player also opens `.zapp` files as floating
panels. Use the controller trigger to select a control or type on the
virtual keyboard. Press B/Y or Back to leave the app. Build both package
types with the current Generation 2 desktop CLI.

This is a development build for headsets with the OpenXR OpenGL ES binding.
The same source package can target PCVR and standalone VR when it declares
`XR: true:` in `AllowedDevices`. Controller input is supported by this build.
Bare-hand input remains a separate porting task.

## Quest headset checks

The APK targets Quest 1, Quest 2, Quest 3, and Quest 3S through OpenXR 1.0
and OpenGL ES. Sideload the same APK on each headset. For Quest 1, use an
already set up headset with the latest firmware available for that model.
Open Pocket Counter and check the panel and trigger. Open Beacon Relay and
check stereo rendering and controller targets. Record results by headset
and firmware version. Quest 3 and 3S share a chipset but report different
eye display sizes, so the player asks OpenXR for the size on each device.

## Build and sideload

Follow the Android SDK, Kotlin and JDK setup in the
[Android player build guide](../../../docs/ANDROID_PORT.md), then run these commands
from the repository root.

```powershell
pwsh -File commands/build-android.ps1 -StandaloneVr
adb install build-android-vr-player/ZSharp-Standalone-VR-Player.apk
```

Use the Generation 2 desktop compiler to package the VR Lab.

```powershell
zsharp package game examples/pcvr-test Standalone-VR-Lab
adb push examples/pcvr-test/Packages/Standalone-VR-Lab.zgame /sdcard/Download/
```

On the headset, open **Z# Standalone VR Player**, choose **Open package**,
and select the lab package. On headsets without a system document picker,
the player lists packages from the app's external games directory. The
first tap shows the directory if it is empty. Copy the game there, then tap
the package picker again.

```powershell
adb push examples/pcvr-test/Packages/Standalone-VR-Lab.zgame /sdcard/Android/data/com.zombieos.zsharp.vrplayer/files/games/
```

Check the stereo image, head and controller tracking, button pointers,
haptics, app panels, and return to the chooser. A real
headset is needed to verify runtime discovery, package selection, frame
timing, and suspend/resume.

After a successful session, the package appears in **Library**. If the
headset launcher supports Android's pinned shortcuts, you can add a
home-screen shortcut from that entry.
