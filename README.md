# showspeed

A small Windows app that shows your real-time internet speed on the taskbar, just left of the system tray.

```
↓ 811.4 KB/s
↑ 230.5 KB/s
```

## Features

- Updates once per second (download ↓ / upload ↑)
- Counts only physical adapters (Wi‑Fi, Ethernet), so traffic through VPN and virtual adapters is not counted twice
- Text colour follows the light/dark taskbar theme
- Follows the tray position and stays on top of the taskbar
- Hides while a fullscreen game or video is running
- Per-monitor DPI aware
- Single instance only
- Right-click menu: start with Windows, exit

## Build

You need Visual Studio with the "Desktop development with C++" workload.

```
build.bat
```

The build produces `showspeed.exe` with no dependencies beyond the system DLLs.

## Requirements

Windows 10 / 11.
