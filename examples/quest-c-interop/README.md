# Universal Native Interop Test

Open the same bytecoded `.zgame` on desktop, the Android phone player, or the
standalone Quest player. The scene and its startup script use Z# on every
player. On desktop and Quest, a second script turns the cube green when the
C call, C++ call, and custom C expression all return the expected numbers.
The cube stays blue on the phone player, which uses the shared Z# scene.
A red cube means a native check returned an unexpected result.

Run these commands from this folder with the current CLI and the Android NDK installed.

```text
zsharp compileccpp . "C/Probe.c,Cpp/Math.cc"
zsharp compileccpp . "C/Probe.c,Cpp/Math.cc" --target SXR
zsharp package game . Universal-Native-Interop --target universal
```

The host build registers the custom syntax so the compiler can parse it. The
SXR build supplies the Android ARM64 libraries the Quest player uses at
runtime. The desktop variant needs libraries for the OS and architecture
where it runs. The example's `.zattributes` keeps the desktop-only startup
message out of both mobile builds and keeps native calls out of Android.
