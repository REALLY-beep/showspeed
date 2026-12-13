# showspeed

A small Windows app that shows your real-time internet speed on the taskbar, just left of the system tray.

```
↓ 811.4 KB/s
↑ 230.5 KB/s
```

## Features

- Shows download ↓ and upload ↑ speed, updated in real time
- Counts only physical adapters (Wi‑Fi, Ethernet), so traffic through VPN and virtual adapters is not counted twice
- Lives inside the taskbar (a child window of it), so it stays visible with the Start menu and flyouts open, and hides together with the taskbar in fullscreen games and videos
- Optional background that follows the taskbar colour live, row by row, with soft edges
- Follows the tray position and comes back by itself after Explorer restarts
- Per-monitor DPI aware
- Single instance only

## Settings

Open the settings window by right-clicking the widget and choosing **Settings…** (**Настройки…**), by double-clicking the widget, or by running `showspeed.exe` again while it is already running. Changes apply immediately.

| Setting | Options |
|---|---|
| Language | Русский / English (defaults to the Windows language) |
| Units | bytes (KB/s, MB/s) or bits (Kbit/s, Mbit/s), like speed tests |
| Update interval | 0.5 / 1 / 2 / 5 seconds |
| Font | any installed font, size 6–24 pt, bold |
| Layout | two lines, or one line |
| Arrows | show or hide ↓ ↑ |
| Colours | follow the light/dark Windows theme, or pick text, download and upload colours |
| Background | taskbar colour at 0–100 % opacity: dims or hides taskbar buttons that reach the widget (0 = transparent) |
| Offset from tray | gap in px, to move the widget further left |
| Start with Windows | on/off |

Settings are stored in `%APPDATA%\ShowSpeed\config.ini`. You can also edit that file by hand; the widget picks up the changes within half a second.

```ini
[General]
language=ru        ; ru | en
[Display]
units=bytes        ; bytes | bits
interval_ms=1000   ; 250–10000
one_line=0
arrows=1
offset_px=4
background_opacity=0   ; 0–100, background in the taskbar colour
[Font]
name=Segoe UI
size_pt=9
bold=0
[Colors]
auto=1             ; 1 = follow the Windows theme, 0 = use the colours below
text=#F0F0F0
download=#5ADC8C
upload=#6EAAFF
```

## Build

You need Visual Studio with the "Desktop development with C++" workload.

```
build.bat
```

The build produces `showspeed.exe` with no dependencies beyond the system DLLs.

## Requirements

Windows 10 / 11.
