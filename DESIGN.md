# WacOS Notch design

The upstream WacOS shell groups status and transient actions into compact native surfaces. The menu bar and Dynamic Island show the current state, while Control Center groups related system controls. For the standalone notch, use the Dynamic Island as the reference for the container and Control Center as the reference for organizing controls inside it. [Upstream WacOS](https://github.com/renzyxx/WacOS/tree/e3adbf85c53511a6776ceaf7620b6cad3762c157)

This guide references upstream revision `e3adbf8`. The standalone renderer’s implementation baseline is the MIT-licensed snapshot `2beced5`. Current upstream has a separate source-available license. [Snapshot license](https://github.com/renzyxx/WacOS/blob/2beced5c913f58ae7740408b492933eace017de2/LICENSE) · [Current upstream license](https://github.com/renzyxx/WacOS/blob/e3adbf85c53511a6776ceaf7620b6cad3762c157/LICENSE)

## Shape and layout

- Anchor the notch at the top center. The upstream idle notch is **184 DIP** wide before activity indicators, and its height follows the menu bar. The pill is a separate compact silhouette. Keep compact activity on a single line and widen the body as needed for album art, lyrics, or status.
- Expand from the same anchor. The upstream standard body is **300 DIP** wide with **106 DIP** of content below the header. The modern notch has curved shoulders at the top and rounded corners below. Leopard uses straighter shoulders and tighter corners. Keep the existing header with icon tabs on the left and settings on the right.
- Draw and hit-test in the same DPI-scaled coordinate space. Give taller views such as Quick Controls room inside the expanded silhouette. Keep the native input bounds aligned with the controls the user sees.

[Upstream notch geometry and layout](https://github.com/renzyxx/WacOS/blob/e3adbf85c53511a6776ceaf7620b6cad3762c157/src/shell/ilha.cpp)

## Theme and typography

| Theme | Surface and control treatment |
| --- | --- |
| Sequoia | Solid dark notch with understated translucent chips. Use a 9 DIP chip radius for the standard controls. |
| Tahoe | Dark notch body with capsule-shaped chips and a subtle glass rim. |
| Golden Gate | Capsule-shaped chips with a more pronounced rim. Frosted material distinguishes the theme on supported upstream surfaces. |
| Leopard | Graphite and Aqua styling with tighter corners, a glossy edge, and Lucida Sans Unicode. Use a 5 DIP chip radius. |

Use white for primary labels and gray for secondary or disabled text. The upstream notch uses about **12.5 DIP** semibold for track titles, **11 DIP** for supporting text, and **10.5 DIP** for time labels. Reuse the selected font family and glyph library. Upstream prefers installed SF Pro Text, Inter, Segoe UI Variable Text, then Segoe UI, with Segoe Fluent Icons or Segoe MDL2 Assets as the Windows icon fallback. [Notch theme and font definitions](https://github.com/renzyxx/WacOS/blob/e3adbf85c53511a6776ceaf7620b6cad3762c157/src/shell/ilha.cpp) · [Font fallbacks](https://github.com/renzyxx/WacOS/blob/e3adbf85c53511a6776ceaf7620b6cad3762c157/src/shell/ui.cpp) · [Material renderer](https://github.com/renzyxx/WacOS/blob/e3adbf85c53511a6776ceaf7620b6cad3762c157/src/shell/liquid.cpp)

## Quick Controls

- Group Wi-Fi and Bluetooth together. Show connection or pairing status beside the relevant control, and put long lists in a scrollable area.
- Give volume and brightness their own labeled controls. Keep playback and notch preferences distinct so users can make changes without leaving the panel.
- Use the notch’s chip states for buttons and the active tab. The renderer’s white overlays are **9% at rest, 15% on hover, and 22% on press**. Keep the native controls on the same dark surface, with system colors in Windows High Contrast. Reserve accent colors for meaningful state, including timer activity and the album-derived color shared by lyrics and the visualizer.
- Put Wi-Fi passwords and Bluetooth PIN prompts within the active view. Give them a visible focus state, a clear way to cancel, and status text for progress or errors.

[Upstream Control Center](https://github.com/renzyxx/WacOS/blob/e3adbf85c53511a6776ceaf7620b6cad3762c157/src/shell/central.cpp) · [Standalone Quick Controls](src/quick_controls.cpp)

## Motion and focus

Use the notch’s existing spring to resize the silhouette and reveal the content. Keep reduced-motion behavior tied to the Windows setting. A compact notch can appear without taking focus. Open it on a deliberate click or when **Open on hover** is enabled. Allow keyboard focus for editable controls and keep **Ctrl+Alt+N**, Auto-hide, and fullscreen behavior consistent across tabs. [Upstream animation](https://github.com/renzyxx/WacOS/blob/e3adbf85c53511a6776ceaf7620b6cad3762c157/src/shell/anim.cpp) · [Standalone notch renderer](src/shell/ilha.cpp)
