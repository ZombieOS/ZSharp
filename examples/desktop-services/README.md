# Pulse

Run the Z# Gen 2 Beta 4.5 desktop runtime from the repository root with

```sh
zsharp run examples/desktop-services/Main.zsharp
```

Pulse is a small top-edge toolbar. It shows CPU load, physical memory in use,
the busiest GPU engine and network traffic in KiB/s. A double dash means a
sample is warming up or unavailable. Keyboard shows the foreground layout's
language when Windows reports it.

- Click **1 s** to switch to **250 ms**, then click again to switch back.
  The interval is a target. Each refresh schedules one more callback after
  accounting for the time spent sampling.
- Click **Pause** to cancel the next sample. **Resume** reads the counters again.
- On Windows, try a fullscreen window on the same display. Pulse hides and
  stops sampling until fullscreen ends. A paused toolbar stays paused.
- **Wi-Fi**, **Bluetooth**, **Tray** and **Keyboard** request Windows panels only
  when clicked. Pick a keyboard layout to request a change for the foreground
  app, or dismiss the menu to keep the current layout.
- Click **Quit** to exit.

[Main.zsharp](Main.zsharp) leaves work-area reservation off. To try a reserved
toolbar on Windows, set `reserveWorkArea: alive:` in the design. This can move
maximized windows. The fullscreen handler in [Controls.zsharp](Controls.zsharp)
keeps that reservation while hidden and releases it on exit.
