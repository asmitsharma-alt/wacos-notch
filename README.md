# WacOS Notch for Windows

WacOS Notch brings a macOS-inspired **Dynamic Island**, **Quick Controls**, **Spotlight-style Search**, and **Live Lyrics** to Windows 11 as a lightweight, standalone native Win32 / Direct2D / DirectComposition application (`~10 MB` idle private working set, software WARP rendering with automatic GPU memory trimming when hidden).

**[Live Website & Interactive Browser Demo → wacos-notch.pages.dev](https://wacos-notch.pages.dev)**

<p align="center">
  <img src="docs/notch.png" alt="Expanded WacOS Notch media player with album art, synced lyric line, seek bar, playback buttons, and audio visualizer" width="440">
  &nbsp;&nbsp;
  <img src="docs/notch-lyrics-compact.png" alt="Compact WacOS Notch with album art, live synced lyric line, and equalizer bars" width="300">
</p>

## Contents

- [Install & Custom Installer](#install--custom-installer)
  - [Installer Screens](#installer-screens)
  - [Installer CLI Flags](#installer-cli-flags)
- [Dynamic Island Overview & Tabs](#dynamic-island-overview--tabs)
  - [Compact Modes, HUDs & Privacy Dots](#compact-modes-huds--privacy-dots)
  - [Expanded Island Tabs & Buttons](#expanded-island-tabs--buttons)
  - [Live lyrics](#live-lyrics)
- [Quick Controls — Every Page & Button](#quick-controls--every-page--button)
- [Quick Search & Terminal Actions](#quick-search--terminal-actions)
  - [Web & AI Shortcuts (`yt`, `gpt`, `opus`, …)](#web--ai-shortcuts-yt-gpt-opus-)
  - [Built-in Search Actions](#built-in-search-actions)
- [Keyboard Shortcuts & Mouse Controls](#keyboard-shortcuts--mouse-controls)
- [System Tray & Gear Menu](#system-tray--gear-menu)
- [Memory & Performance Design](#memory--performance-design)
- [Build from Source](#build-from-source)
- [Storage & Environment Variables](#storage--environment-variables)
- [Source Map](#source-map)
- [Credits & License](#credits--license)

---

## Install & Custom Installer

Download and run **`WacOSNotch-Setup-x64.exe`** from **[wacos-notch.pages.dev](https://wacos-notch.pages.dev)** (interactive web demo & verified downloads) or [GitHub Releases](https://github.com/asmitsharma-alt/wacos-notch/releases/latest).

WacOS Notch ships with a **native Direct2D installer and uninstaller**. It installs for the current user under `%LOCALAPPDATA%\Programs\WacOS Notch` by default and registers in **Windows Settings → Apps → Installed apps → WacOS Notch**. Setup closes the running app from the selected installation folder before replacing or removing files.

### Installer Screens

| Screen | Controls & Behavior | Preview |
| --- | --- | --- |
| **Ready to Install** | Shows the destination for your Windows account. Buttons include **Install**, **Customize**, **View MIT License**, **Minimize** (`–`), and **Close** (`×`). | <img src="docs/installer-ready.png" alt="Custom Direct2D installer ready screen with Install, Customize, and View MIT License" width="380"> |
| **Customize Drawer** | Select **Customize** to expand or collapse the options below the action row. Includes **Browse…** and checkboxes for **Start WacOS Notch automatically with Windows**, **Add Start Menu shortcut**, and **Launch WacOS Notch when finished**. | <img src="docs/installer-customize.png" alt="Expanded Customize drawer showing Install folder picker and three option checkboxes" width="380"> |
| **MIT License Viewer** | Built-in scrollable monospace MIT License viewer (`View MIT License` link) with **Back** button and `Esc` support. | <img src="docs/installer-license.png" alt="Built-in MIT License viewer with scrollable license text and Back button" width="380"> |
| **Install Complete** | Live Direct2D progress bar transitions to **All set** with **Launch WacOS Notch** and **Done** buttons. | <img src="docs/installer-done.png" alt="Installer completion screen with Launch WacOS Notch and Done buttons" width="380"> |
| **Existing Install Detection** | Re-running `WacOSNotch-Setup-x64.exe` when already installed shows **WacOS Notch is installed** (`Settings preserved`) with **Update**, **Customize**, and **Uninstall**. | <img src="docs/installer-installed.png" alt="Existing installation detected screen with Update, Customize, and Uninstall buttons" width="380"> |
| **Custom Uninstaller** | Triggered via Settings → Apps, `WacOSNotch-Setup.exe --uninstall`, or **Uninstall** in setup. Displays target folder, optional **[ ] Also delete saved settings & preferences** checkbox, **Uninstall now**, and **Cancel**. | <img src="docs/installer-uninstall.png" alt="Custom Direct2D uninstaller confirmation screen with optional delete settings checkbox" width="380"> |

### Installer CLI Flags

| Flag | Description |
| --- | --- |
| `--silent`, `/SILENT`, `/VERYSILENT` | Run headlessly without showing UI windows. |
| `--dir=<path>`, `/dir=<path>` | Choose the folder for a fresh installation. Uninstall first to move an existing installation. |
| `--uninstall`, `/uninstall` | Launch directly into uninstall mode (or silent uninstall when paired with `/VERYSILENT`). |
| `--delete-data` | Also remove `%LOCALAPPDATA%\StandaloneWacOSNotch` (settings and shelf state) during uninstall. |

---

## Dynamic Island Overview & Tabs

The Dynamic Island docks cleanly at the top-center of your primary display in one of three selectable styles (**Notch**, **Pill**, or **Activity only**) and four visual themes (**Sequoia**, **Tahoe**, **Golden Gate**, **Leopard** — see [DESIGN.md](DESIGN.md) for styling specs).

### Compact Modes, HUDs & Privacy Dots

Even when collapsed, the compact island reacts live to Windows activity:

- **Now Playing Pill** — Displays album art, album-tinted audio bars, and an optional live lyric line with progressive highlighting when word or syllable timing is available. Auto-widens to fit the lyrics.
- **Timer Pill** — Displays a compact live countdown ring/clock while a timer is running.
- **Transient HUD Overlays** — Briefly animates volume/mute changes (`Show volume`), **Caps Lock** state toggles, and **AC power / low battery** alerts (20%, 10%, 5%).
- **Peek Activity Cards** — Surfaces newly finished browser downloads (click to open Explorer with the file selected), countdown completion alerts, and Windows toast notifications (`Show Windows notifications`, depending on Windows desktop notification access).
- **Privacy Dots** — Live microphone (orange) and camera (green) active indicators when capture hardware is in use.
- **Fullscreen Auto-Hide** — Automatically hides whenever a fullscreen game, video, or presentation occupies the foreground monitor.

### Expanded Island Tabs & Buttons

Click the compact notch (or enable **Open on hover**) to open the expanded island. The top bar contains **6 tabs** plus the **Settings gear** button (`⚙`, opens the WacOS Notch popup menu):

| Tab | What It Does & Every Control | Screenshot |
| --- | --- | --- |
| **Home (Media Player)** | Album art thumbnail (**click art** to focus/activate the playing media app), track title & artist, scrollable lyric line (hover + **mouse wheel** to read plain lyrics), interactive **Seek bar** (click anywhere to scrub), **Shuffle**, **Previous**, **Play / Pause**, **Next**, **Audio output** shortcut (`ms-settings:sound`), and dynamic equalizer visualization. | <img src="docs/notch.png" alt="Expanded Home media player tab" width="420"> |
| **Timer** | One-click countdown presets: **1 min**, **3 min**, **5 min**, **10 min**, **15 min**, and **30 min**. Active timers reveal **Pause / Resume**, **+1 min**, and **Stop (`×`)**, plus a persistent compact countdown pill when collapsed. | <img src="docs/notch-timer.png" alt="Timer tab showing 1, 3, 5, 10, 15, and 30 minute presets" width="420"> |
| **Clipboard** | Session-only text clipboard history storing up to the latest **4** copied snippets. **Click** any entry to copy it back to the clipboard immediately, or click **Clear** to wipe history. | <img src="docs/notch-clipboard.png" alt="Clipboard history tab" width="420"> |
| **File Shelf** | Temporary drag-and-drop pocket holding up to **24** files across sessions. Drag files from Explorer onto the notch to pin them, drag files back out into any app, **click** an item to open it, **right-click** an item to remove it from the shelf (without deleting from disk), or click **Clear**. | <img src="docs/notch-shelf.png" alt="File Shelf drag-and-drop pocket tab" width="420"> |
| **System Monitor** | Real-time sparkline telemetry cards for **CPU (`%`)**, **Memory (`%`)**, and **Network throughput** (**`↓` download / `↑` upload in KB/s**). | <img src="docs/notch-stats.png" alt="System Monitor tab with CPU, Memory, and Network sparklines" width="420"> |
| **Quick Controls** | Compact control-center launcher embedded inside the expanded notch (full breakdown below). | <img src="docs/notch-quick-controls.png" alt="Quick Controls tab embedded in expanded notch" width="380"> |

### Live lyrics

- [Better Lyrics](https://docs.betterlyrics.org/docs/providers), [Unison](https://unison.betterlyrics.org), [BiniLyrics](https://lyrics.binimum.org), and [LyricsPlus](https://github.com/ibratabian17/LyricsPlus) can supply word or syllable timing. [LRCLIB](https://lrclib.net/docs) runs in parallel so line-synced lyrics can appear while those providers are still loading. The notch upgrades to the first result with finer timing. It can also try the am-lyrics Genius gateway for plain text when no lyrics have appeared.
- Set `lyrics_contact_email` under `[Notch]` in `%LOCALAPPDATA%\StandaloneWacOSNotch\settings.ini` and restart to enable [lrc.red](https://lrc.red/api), including BiniLyrics results hosted there. The provider requires a contact email in the User-Agent. The info button in expanded Home shows source links and any available contributor credit.
- While lyrics are enabled, lookups send the playing track's title, artist, and available album and duration to the providers they query. Results are cached in memory. The native highlighting and line transitions take inspiration from [am-lyrics](https://github.com/binimum/am-lyrics).
- Timestamped `.lrc` lines update live in both the expanded player and the compact notch. When only plain lyrics are available, hover over the lyric line inside the Home tab and scroll with the mouse wheel.
- Toggle anytime via **Lyrics on / Lyrics off** in Quick Controls Overview or **Show lyrics** in the tray menu.

---

## Quick Controls — Every Page & Button

Open **Quick Controls** from the sliders tab inside the expanded notch, from the tray menu, via Quick Search actions (`notch:wifi`, `notch:display`, etc.), or directly via the global hotkey (opens straight to **Search**). Every sub-page is keyboard-navigable (`Esc` goes back / closes).

Select **Customize** in Quick Controls or right-click the notch header. Drag buttons within or between **Notch header** and **Quick Controls**. The drop indicator shows where a button will land. Use **Ctrl+↑/↓** to move a focused button between sections and **Ctrl+←/→** to reorder it. Changes save automatically. Select **Reset layout** to restore the defaults. The header holds up to six movable buttons alongside the pinned Quick Controls and Settings buttons.

<table>
  <tr>
    <td width="50%" valign="top">
      <strong>1. Overview</strong><br>
      <ul>
        <li>Top row — <strong>Wi-Fi</strong> · <strong>Bluetooth</strong> · <strong>Hotspot</strong> · <strong>Sound</strong> · <strong>Display</strong></li>
        <li>Middle row — <strong>Search</strong> · <strong>Notch</strong></li>
        <li>Media row — <strong>Previous</strong> · <strong>Play / Pause</strong> · <strong>Next</strong> · <strong>Lyrics</strong></li>
        <li>Hover over an overview icon to see its name. Inside each page, buttons display their names.</li>
      </ul>
    </td>
    <td width="50%" align="center">
      <img src="docs/notch-quick-controls.png" alt="Quick Controls Overview page" width="360">
    </td>
  </tr>
  <tr>
    <td valign="top">
      <strong>2. Search</strong><br>
      <ul>
        <li><strong>‹ Back</strong> — Return to Overview</li>
        <li><strong>Search box</strong> — Live query input (apps, files, folders, paths, math, URLs, bangs)</li>
        <li><strong>Open</strong> / <strong>Copy</strong> — Launches selected result (or copies inline math result)</li>
        <li><strong>Terminal</strong> (<code>Ctrl+T</code>) — Opens selected folder or file’s parent folder in Windows Terminal (<code>wt.exe</code>) or PowerShell</li>
        <li><strong>App: &lt;Browser&gt;</strong> — Shows active search browser; click to open Search Settings</li>
        <li><strong>Settings</strong> — Opens the Search Settings page</li>
      </ul>
    </td>
    <td align="center">
      <img src="docs/page-search.png" alt="Quick Search results page" width="360">
    </td>
  </tr>
  <tr>
    <td valign="top">
      <strong>3. Search Folder &amp; Path Detection</strong><br>
      <ul>
        <li>Supports quoted paths from Explorer’s <em>Copy as path</em> as well as direct folder/file paths</li>
        <li>Highlights exact path match with enabled <strong>Open</strong> and <strong>Terminal</strong> (<code>Ctrl+T</code>) buttons</li>
      </ul>
    </td>
    <td align="center">
      <img src="docs/page-search-folder.png" alt="Quick Search direct folder query with Terminal button active" width="360">
    </td>
  </tr>
  <tr>
    <td valign="top">
      <strong>4. Search Settings</strong><br>
      <ul>
        <li><strong>‹ Back</strong> — Return to Search</li>
        <li><strong>Alt+Space</strong> — One-click preset for global Search hotkey</li>
        <li><strong>Ctrl+Alt+Space</strong> — Alternate collision-free hotkey preset</li>
        <li><strong>Custom shortcut button</strong> — Interactive key capture (requires <code>Ctrl</code>, <code>Alt</code>, or <code>Shift</code> + key; <code>Esc</code> cancels)</li>
        <li><strong>Browser list</strong> — Pick <em>System default</em> or any detected browser; active choice shows <code>· Active</code> badge</li>
        <li><strong>Use app</strong> — Apply selected browser from list</li>
        <li><strong>Choose .exe…</strong> — Browse for any custom browser executable</li>
        <li><strong>Web: Google / YouTube / DDG</strong> — Click to cycle the default fallback web engine</li>
      </ul>
    </td>
    <td align="center">
      <img src="docs/page-search-settings.png" alt="Search Settings page with hotkey presets, browser selector, and fallback search engine toggle" width="360">
    </td>
  </tr>
  <tr>
    <td valign="top">
      <strong>5. Wi-Fi &amp; Mobile Hotspot</strong><br>
      <ul>
        <li><strong>‹ Back</strong> — Return to Overview</li>
        <li><strong>Wi-Fi on / off</strong> — Toggle wireless radio power</li>
        <li><strong>Hotspot on / off</strong> — Start/stop Windows Mobile Hotspot directly</li>
        <li><strong>Refresh</strong> — Re-scan nearby SSIDs</li>
        <li><strong>Network list</strong> — Signal %, Saved / Connected / Open / Secured status</li>
        <li><strong>Connect</strong> (or <strong>Connected</strong> / <strong>Location settings</strong> if Windows requires location permission)</li>
        <li><strong>Windows settings</strong> — Opens <code>ms-settings:network-wifi</code></li>
        <li><em>Inline WPA2/WPA3 Password Prompt:</em> Password input + <strong>[ ] Remember network</strong> + <strong>Connect</strong> / <strong>Cancel</strong></li>
      </ul>
    </td>
    <td align="center">
      <img src="docs/page-wifi.png" alt="Wi-Fi and Hotspot control page" width="360">
    </td>
  </tr>
  <tr>
    <td valign="top">
      <strong>6. Bluetooth</strong><br>
      <ul>
        <li><strong>‹ Back</strong> — Return to Overview</li>
        <li><strong>Bluetooth on / off</strong> — Toggle Bluetooth adapter radio</li>
        <li><strong>Refresh</strong> — Scan paired and nearby discoverable devices</li>
        <li><strong>Device list</strong> — Displays connection &amp; paired status</li>
        <li><strong>Pair device</strong> / <strong>Paired</strong> — Initiate pairing directly inside the notch</li>
        <li><strong>Windows settings</strong> — Opens <code>ms-settings:bluetooth</code></li>
        <li><em>Inline Pairing Prompt:</em> PIN entry or numeric comparison <strong>Confirm</strong> / <strong>Cancel</strong></li>
      </ul>
    </td>
    <td align="center">
      <img src="docs/page-bluetooth.png" alt="Bluetooth device and pairing page" width="360">
    </td>
  </tr>
  <tr>
    <td valign="top">
      <strong>7. Sound &amp; Audio Outputs</strong><br>
      <ul>
        <li><strong>‹ Back</strong> — Return to Overview</li>
        <li><strong>Volume slider</strong> — Smooth 0–100% master endpoint volume slider</li>
        <li><strong>Mute / Unmute</strong> — Toggle system mute</li>
        <li><strong>Sound settings</strong> — Opens <code>ms-settings:sound</code></li>
        <li><strong>Audio output list</strong> — Click or double-click any playback device to switch Console, Multimedia, and Communications defaults simultaneously</li>
      </ul>
    </td>
    <td align="center">
      <img src="docs/page-sound.png" alt="Sound volume slider, Mute button, and audio output device list" width="360">
    </td>
  </tr>
  <tr>
    <td valign="top">
      <strong>8. Display Brightness</strong><br>
      <ul>
        <li><strong>‹ Back</strong> — Return to Overview</li>
        <li><strong>Brightness slider</strong> — Smooth 0–100% panel slider supporting both built-in laptop displays (WMI) and external DDC/CI monitors</li>
        <li><strong>Display settings</strong> — Opens <code>ms-settings:display</code></li>
      </ul>
    </td>
    <td align="center">
      <img src="docs/page-display.png" alt="Display brightness slider and Display settings button" width="360">
    </td>
  </tr>
  <tr>
    <td valign="top">
      <strong>9. Notch Style, Transparency &amp; Click-through</strong><br>
      <ul>
        <li><strong>‹ Back</strong> — Return to Overview</li>
        <li><strong>Island shape</strong> — Switch between <strong>Notch</strong>, <strong>Pill</strong>, and <strong>Activity only</strong> live</li>
        <li><strong>Theme</strong> — Opens theme switcher (Sequoia, Tahoe, Golden Gate, Leopard)</li>
        <li><strong>Auto-hide</strong> — Opens Auto-hide delay picker (Off, 10s, 20s, Custom 1–3600s)</li>
        <li><strong>Search &amp; browser</strong> — Jump straight to hotkey &amp; browser configuration</li>
        <li><strong>Click-through</strong> — Toggle persistent pointer pass-through (<code>WS_EX_TRANSPARENT</code>) to interact with browser tabs and windows behind the notch</li>
        <li><strong>Transparency mode &amp; Level</strong> — Toggle translucent backdrop and adjust opacity from <code>0%</code> (invisible backdrop) to <code>100%</code></li>
      </ul>
    </td>
    <td align="center">
      <img src="docs/page-notch.png" alt="Notch style, Theme, Auto-hide, and Search settings page" width="360">
    </td>
  </tr>
</table>

---

## Quick Search & Terminal Actions

Press **Alt+Space** (or **Ctrl+Alt+Space** if Alt+Space was already claimed on first run) from any app to pop open Spotlight Search right below the notch:

- **Instant Local Search (`< 25 ms`)** — An in-memory compact UTF-8 `FileArena` indexes up to **18,000** hot user files/folders (`Desktop`, `Documents`, `Downloads`, `Pictures`, `Videos`, `Music`, your user profile, and fixed local drives while filtering build/system noise such as `.git`, `node_modules`, `.obj`, `.pdb`, and `.dir`). Windows Search (`Search.CollatorDSO`) and an async deep filesystem BFS supplement results in the background as you type.
- **Desktop App Launcher** — Indexes Start Menu shortcuts, Desktop shortcuts, and Windows `App Paths` while intentionally filtering out legacy UWP/Microsoft Store noise (`shell:AppsFolder`).
- **Inline Math Calculator** — Type arithmetic expressions using `+`, `-`, `*`, `/`, `%`, and parentheses (e.g., `24 * 365` or `(1920 / 16) * 9`) to see `= answer` immediately; press `Enter` or click **Copy** to copy the result to the clipboard.
- **Direct Paths & URLs** — Paste any URL (`https://...`, `github.com/user/repo`) or local file/folder path (including Explorer's quoted `"Copy as path"`) to launch it or open it in Terminal immediately.
- **Open Folder in Terminal (`Ctrl+T` or `Terminal`)** — Select any matched folder (or any file inside a folder) and press `Ctrl+T` to open that folder directly in **Windows Terminal** (`wt.exe -d`) or **PowerShell** (`powershell.exe -NoExit`).

### Web & AI Shortcuts (`yt`, `gpt`, `opus`, …)

Put a site/AI keyword at the **beginning** (`yt lofigirl`, `gpt explain RAII`) **or end** (`lofigirl yt`, `explain RAII gpt`), or type the bare keyword alone (e.g. `yt`, `gpt`, `opus`) to open its home page in your chosen Quick Search browser:

| Keyword | Target | Query URL / Behavior |
| --- | --- | --- |
| `yt` | **YouTube** | Searches `youtube.com/results?search_query=...` (or opens `youtube.com`) |
| `gpt` | **ChatGPT** | Sends prompt to `chatgpt.com/?q=...` (or opens `chatgpt.com`) |
| `opus` | **Claude** | Opens `claude.ai/new?q=...` with your prompt (or opens `claude.ai/new`) |
| `g` | **Google** | Searches `google.com/search?q=...` |
| `gh` | **GitHub** | Searches `github.com/search?q=...` |
| `ddg` | **DuckDuckGo** | Searches `duckduckgo.com/?q=...` |
| `w` | **Wikipedia** | Searches `en.wikipedia.org/wiki/Special:Search?search=...` |
| `maps` | **Google Maps** | Searches `google.com/maps/search/...` |
| `r` | **Reddit** | Searches `reddit.com/search/?q=...` |

> Need a different default browser just for Quick Search (e.g. Brave for work links while Edge stays your Windows default)? Pick it in **Search Settings → App: `<Browser>` → Use app / Choose .exe…**.

### Built-in Search Actions

Typing keywords like `wifi`, `hotspot`, `bluetooth`, `sound`, `display`, `apps`, `endsafe`, `settings`, `timer`, or `shelf` surfaces instant actions without leaving the keyboard:

- **Notch Panels**: `Wi-Fi Controls`, `Bluetooth Controls`, `Sound & Audio Output`, `Display Brightness`, `Search Settings & Browser`, `Notch Theme & Style`, `Timer`, `File Shelf`
- **Windows Settings & Tools**: `Windows Settings`, `Windows Wi-Fi Settings`, `Mobile Hotspot Settings`, `Windows Bluetooth Settings`, `Windows Sound Settings`, `Windows Display Settings`, `Default Apps Settings`, `Installed Apps`, `Power & Battery`, `Windows Update`, `Task Manager`, `Control Panel`

---

## Keyboard Shortcuts & Mouse Controls

### Global & Panel Shortcuts

| Shortcut / Action | Where It Works | Action |
| --- | --- | --- |
| **Alt+Space** *(customizable)* | Anywhere in Windows | Open / dismiss **Quick Search** (falls back to **Ctrl+Alt+Space** on first launch if `Alt+Space` is taken) |
| **Ctrl+Alt+N** | Anywhere in Windows | **Show / hide** the Dynamic Island (resets Auto-hide timer when shown) |
| **Hold Alt** | Anywhere in Windows | Temporarily **hide notch & pass clicks through** while held, restoring cleanly on release |
| **↑ / ↓** | Inside Quick Search box | Move result selection up/down without leaving the text cursor |
| **Enter** | Quick Search / Prompts | Open selected item / copy math answer / submit Wi-Fi password or Bluetooth PIN |
| **Enter** | Custom Installer | Trigger focused control or primary action (`Install`, `Update`, `Uninstall now`, `Launch WacOS Notch`, `Back`) |
| **Ctrl+T** | Inside Quick Search | Open selected folder (or file’s parent folder) in **Windows Terminal / PowerShell** |
| **Double-click** | Search / Sound / Wi-Fi / BT / Apps lists | Execute / switch audio output / connect / pair / activate |
| **Esc** | Search / Sub-pages / Prompts | Clear search query → return to Overview/dismiss panel; cancel inline prompt or custom hotkey capture |
| **Tab / Shift+Tab / Space** | Quick Controls & Custom Installer | Navigate controls by keyboard and activate focused buttons/checkboxes |

### Notch Mouse & Wheel Gestures

| Gesture | Target | Behavior |
| --- | --- | --- |
| **Left-click** | Compact island (or top-center edge if hidden) | Expand/collapse notch |
| **Hover** *(when Open on hover is on)* | Compact island | Automatically expand notch; retract when pointer leaves |
| **Right-click** | Any Shelf file item | Remove item from File Shelf (keeps original file on disk) |
| **Right-click** | Expanded notch body | Collapse notch |
| **Click album art** | Home tab | Bring playing media application window to the foreground |
| **Click seek bar** | Home tab | Scrub playback position directly |
| **Mouse wheel** | Plain lyric line on Home tab | Scroll through full plain lyrics |
| **Drag & Drop** | Expanded notch (File Shelf) | Drop files in to store on the shelf; drag shelf items out into any app |

---

## System Tray & Gear Menu

Right-click or left-click the **WacOS Notch tray icon** (or click the **⚙ gear icon** in the top-right of the expanded notch):

- **Shape**: `Notch` · `Pill` · `Activity only`
- **Theme**: `Sequoia` · `Tahoe` · `Golden Gate` · `Leopard`
- **Open on hover** (checkbox)
- **Auto-hide** submenu: `Off` · `10 seconds` · `20 seconds` · `Custom…` (`1–3600` seconds)
- **Toggles**: `Show volume` · `Show Windows notifications` · `Show lyrics` · `Click-through mode` · `Start with Windows`
- **Transparency submenu**: Toggle transparency mode and quick opacity presets (`0%`, `25%`, `50%`, `75%`, `100%`)
- **Actions**: `Quick Search` *(shows active hotkey)* · `Quick Controls` · `Show / hide notch  Ctrl+Alt+N` · `Exit`

---

## Memory & Performance Design

WacOS Notch is tuned to stay unobtrusive in both memory and CPU usage:

- **WARP & Software `DCRenderTarget`** — Quick Controls and the Custom Installer draw via Direct2D onto a single `CreateDIBSection` software surface instead of heavy GPU/WebView2 stacks (`Setup` needs zero runtime dependencies).
- **Aggressive Surface & Cache Release** — When hidden, the island frees GPU surfaces (`ui::GpuFree` + `ui::TrimGpu()`) and Quick Controls releases its DIB/Direct2D canvas (`ReleaseSurface()`), clears transient lists with `shrink_to_fit()`, and trims the CRT heap (`_heapmin()`).
- **Compact `FileArena`** — Hot file index stores packed UTF-8 path records in contiguous memory (~18k entries) rather than bloated per-item STL objects, keeping idle **Private Working Set around `~10 MB`** (`~26 MB` during active Search queries).

---

## Build from Source

Requires **CMake 3.24+**, **Visual Studio 2022** (**Desktop development with C++**), and a **Windows 10/11 SDK** with C++/WinRT headers. Both `WacOSNotch.exe` and the custom self-extracting `WacOSNotch-Setup-x64.exe` are built cleanly by CMake with zero external installer tools:

```powershell
cmake -S . -B out -G "Visual Studio 17 2022" -A x64
cmake --build out --config Release --parallel
ctest --test-dir out -C Release --output-on-failure
```

Build outputs:
- Application binary: `.\out\Release\WacOSNotch.exe`
- Custom self-extracting installer/uninstaller: `.\out\installer\WacOSNotch-Setup-x64.exe`

CMake uses `payload_packer.exe` to compress `WacOSNotch.exe` and `LICENSE` into an LZMS resource for the selected build configuration. CTest checks button layouts, Search, and the installer lifecycle. The installer test uses a temporary directory and a dedicated registry key.

---

## Storage & Environment Variables

| Item | Details |
| --- | --- |
| **Settings & Shelf State** | Stored in `%LOCALAPPDATA%\StandaloneWacOSNotch\settings.ini` and shelf state files inside `%LOCALAPPDATA%\StandaloneWacOSNotch\`. |
| **`WACOS_NOTCH_SYMBOLS`** | Optional. Set to the full path of `icones\simbolos` from a matching WacOS snapshot before launch to load custom SVG symbol assets instead of default Segoe Fluent / Segoe MDL2 glyphs. *(WacOS Notch also automatically uses **SF Pro Text** if installed, falling back to Inter / Segoe UI Variable / Segoe UI.)* |
| **`WACOS_SETUP_TEST_ROOT`** | Optional developer variable for sandboxing installer/uninstaller runs into a test root directory instead of `%LOCALAPPDATA%`. |

---

## Source Map

| Path | Role |
| --- | --- |
| `src/standalone.cpp` | Entry point, system tray & popup menus, global hotkeys (`Ctrl+Alt+N` + configurable Quick Search), low-level Caps Lock hook, audio endpoint monitoring & switching, fullscreen & session-lock detection, Windows toast notification listener, startup registration, and `settings.ini` persistence. |
| `src/shell/ilha.cpp` | Core Dynamic Island layout, physics/springs, compact HUDs & privacy dots, Home player, Timer, Clipboard, Drag-and-drop File Shelf, System Monitor graphs, and Search/Peek host triggers. |
| `src/shell/ui.cpp`, `anim.cpp`, `liquid.cpp`, `shell.h` | Direct2D & DirectComposition surface management, 120Hz frame clock, animation timing, Sequoia/Tahoe/Golden Gate/Leopard glass styling, and GPU trimming. |
| `src/quick_controls.cpp`, `quick_controls.h` | Standalone borderless Quick Controls overlay window: Overview, Wi-Fi, Bluetooth, Sound, Display, Notch, Search, Search Settings, custom key capture, sliders, inline password and pairing prompts. |
| `src/quick_search.cpp`, `quick_search.h` | Instant Spotlight engine: compact UTF-8 `FileArena` pre-indexer, Windows Search (`Search.CollatorDSO`) + async deep BFS, Start Menu & `App Paths` launcher (UWP excluded), inline math evaluator, URL/path handling, `yt`/`gpt`/`opus`/web bangs, browser detection, and `Ctrl+T` Terminal launcher. |
| `src/quick_devices.cpp`, `quick_devices.h` | Wi-Fi scanning & WPA2/WPA3 connection, Windows Mobile Hotspot toggling (`NetworkOperatorTetheringManager`), Bluetooth scanning & inline PIN pairing, and WMI + DDC/CI display brightness control. |
| `src/lyrics.cpp`, `lyrics.h` | Lyrics provider clients, TTML and LRC parsing, and timed lyric data. |
| `src/installer/packer.cpp`, `setup.cpp`, `setup.rc`, `setup_resources.h` | Payload packer and Chrome-style native Direct2D self-extracting installer & uninstaller (`WacOSNotch-Setup-x64.exe`). |
| `src/comum/`, `src/comum/vector_icons.h`, `src/settings.rc`, `src/settings_resources.h` | Shared icons, vector paths, localization helpers, glass border primitives, typography helpers, and resource dialogs (custom Auto-hide delay dialog). |

---

## Credits & License

- **renzyxx** and the WacOS contributors wrote the original notch, renderer, and animation code. This standalone Windows port is based on the MIT-licensed WacOS snapshot at commit [`2beced5`](https://github.com/renzyxx/WacOS/tree/2beced5c913f58ae7740408b492933eace017de2) ([Upstream project](https://github.com/renzyxx/WacOS) · [MIT license](LICENSE)).
- This snapshot includes session-only text clipboard history; later upstream WacOS releases add persistent history and additional indicators under a separate source-available license ([Current upstream license](https://github.com/renzyxx/WacOS/blob/main/LICENSE)).
