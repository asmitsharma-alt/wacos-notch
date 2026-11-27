# WacOS Notch for Windows

WacOS Notch brings WacOS’s Dynamic Island to Windows 11 as a standalone app. The overlay sits at the top of the primary display and expands when you hover or click. It uses the original Win32, Direct2D, and DirectComposition code and runs alongside the Windows taskbar.

![WacOS Notch expanded on the Timer tab against a solid backdrop](docs/notch.png)

## Install

Download and run `WacOSNotch-Setup-x64.exe`. The installer creates a Start menu shortcut for your Windows account and runs without administrator rights. To uninstall, open **Settings → Apps → Installed apps → WacOS Notch**. [Latest release](https://github.com/asmitsharma-alt/wacos-notch/releases/latest)

## Use the notch

- Hover or click to open the notch. The tabs include media playback, timer presets, clipboard history, a drag-and-drop file shelf, and system graphs.
- Timed lyrics follow playback between the album cover and visualizer, using the same color as the visualizer. The notch can widen for lyrics while keeping its usual height. Scroll over the lyrics in the expanded player when only plain text is available.
- Right-click the WacOS Notch icon near the clock and open **Settings** to choose a mode or theme. The notch’s gear opens the same controls.
- Right-click the notch to toggle **Click-through mode**. The notch stays visible and left clicks reach the window underneath. You can also change the mode in tray **Settings**.
- Shift-right-click a file on the expanded shelf to remove it from the shelf.
- Select **Start with Windows** in the same menu to launch WacOS Notch when you sign in. Select it again to turn startup off.
- Volume changes, Caps Lock, downloads, and supported privacy events can appear in the notch. Windows notification previews depend on notification access and may be unavailable to an unpackaged desktop app.

## Build and run

Use CMake 3.24 or later and Visual Studio 2022 with **Desktop development with C++** and a Windows SDK with C++/WinRT headers. Run these commands from the repository root.

```powershell
cmake -S . -B out -G "Visual Studio 17 2022" -A x64
cmake --build out --config Release --parallel
.\out\Release\WacOSNotch.exe
```

To build the installer, compile [`installer/WacOSNotch.iss`](installer/WacOSNotch.iss) with Inno Setup 6.7.3 after building the Release configuration. The installer is written to `out\installer`.

The app stores its settings and file shelf under `%LOCALAPPDATA%\StandaloneWacOSNotch`. The audio output shortcut opens Windows Sound settings.

Lyric lookup uses the title and artist provided by the active Windows media session, plus the album and duration when available. The app sends those fields to LRCLIB and caches recent results in memory. You can turn lookups off in the tray or gear menu under **Show lyrics (LRCLIB)**. [LRCLIB API](https://lrclib.net/docs) · [LRCLIB source](https://github.com/tranxuanthang/lrclib)

The executable uses Windows glyphs by default. For matching glyphs on a personal machine, set `WACOS_NOTCH_SYMBOLS` to the full path of the `icones\simbolos` folder in your own copy of the matching WacOS revision before launching. WacOS’s renderer picks SF Pro Text if it is already installed.

## Source map

| File | Role |
| --- | --- |
| `src/shell/ilha.cpp` | Original notch layout, animation, rendering, player, timer, text clipboard, file shelf, system graphs, and activity previews. The standalone changes use the notch's own DPI, isolate shelf storage, load a Windows glyph fallback, and route media activation through the host. |
| `src/shell/ui.cpp`, `anim.cpp`, `liquid.cpp` | Original Direct2D and DirectComposition rendering, animation clock, and theme effects. |
| `src/shell/shell.h`, `src/comum/` | Shared declarations, typography, translations, icons, and theme helpers. |
| `src/standalone.cpp` | Windows entry point, system tray, settings, fullscreen detection, volume and Caps Lock, notification listener, and app activation. |

In WacOS, the shell starts the notch in `src/shell/main.cpp`. `src/shell/menubar.cpp` supplies the menu bar height, `src/shell/som.cpp` forwards volume events, `src/shell/notificacoes.cpp` forwards notification banners, and `src/ajustes/paginas.cpp` provides its settings page. The standalone host supplies those connections directly to Windows.

## Credits and license

renzyxx and the WacOS contributors wrote the original notch, renderer, and animation code. The standalone app is based on the MIT-licensed WacOS snapshot at commit `2beced5`. [Upstream project](https://github.com/renzyxx/WacOS) · [Source snapshot](https://github.com/renzyxx/WacOS/tree/2beced5c913f58ae7740408b492933eace017de2) · [MIT license](LICENSE)

This snapshot has session-only text clipboard history. Later WacOS releases add persistent clipboard and file history, brightness and screenshot indicators, and automatic shelf reveal while dragging. Those releases use a separate source-available license. [Current upstream license](https://github.com/renzyxx/WacOS/blob/main/LICENSE)
