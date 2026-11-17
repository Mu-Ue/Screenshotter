# Screenshotter

A tiny Print Screen replacement for Windows (C++, plain Win32). Idle RAM is about 1–2 MB, the exe is about 170 KB, and it has no dependencies.

## Build & run
- `build.bat` builds `build\Screenshotter.exe` (needs MSVC Build Tools). `build.bat test` runs the self-test.
- Launch the exe once. It registers itself to start with Windows (`HKCU\...\Run`) and shows a tray icon. Left-click the icon to take a screenshot; right-click it to Exit.

## Project layout
| File | Responsibility |
|---|---|
| `src/app.cpp` | Entry point: single instance, autostart, PrtSc hotkey, tray icon |
| `src/overlay.*` | Fullscreen overlay window: selection, resize/move, input, painting, clipboard |
| `src/toolbar.*` | Toolbar items, layout next to the selection, hit-testing, drawing |
| `src/canvas.*` | Captured image, pen and highlighter strokes, undo/redo |
| `src/save.*` | Ctrl+S: Save As dialog and PNG encoding |
| `src/capture.*` | Monitor capture (DXGI Desktop Duplication, GDI fallback) |
| `src/ui.*` | DPI scaling, fonts, GDI+ lifetime, drawing primitives |
| `src/geometry.h` | Pure rect math (selection, edge grabbing, resizing) |
| `src/palette.h` | The 6 colors and highlighter blends |
| `tests/selftest.cpp` | Self-test of geometry and toolbar logic (`build.bat test`) |

## Use
1. Press **PrtSc**. The monitor under the mouse freezes and dims.
2. **Drag** to select an area. A toolbar appears next to the selection.
3. Adjust: drag the **corners or sides** to resize, or drag **inside** to move (Select tool, `S`). Dragging outside starts a new selection.
4. Draw inside the selection with the **Pen** (`P`) or the **Highlighter** (`H`). The 6 colors (`1`–`6`: red, yellow, green, blue, white, black) work for both. On light content the highlighter works like a real marker: saturated color with crisp, readable text. On dark content it lays down a clearly visible color wash. White lightens; black darkens strongly, which you can use to black out details.
5. **Ctrl+Z / Ctrl+Y** undo and redo strokes.
6. **Ctrl+C** or **Enter** copies the selection and closes. **Ctrl+S** saves it as PNG: the Save As dialog opens in `Pictures\Screenshotter` (created if missing) with a timestamped name. Cancel to keep editing. **Esc** closes, even if you've clicked into another monitor or app in the meantime. **Right-click** clears the selection; a second right-click closes.

## Fullscreen games
Capture uses DXGI Desktop Duplication, so borderless and "fullscreen-optimized" DX/Vulkan/OpenGL games are captured as you see them. Old DX9-era games in true exclusive fullscreen will minimize while the overlay is open; the image is still correct. Focus goes back to the game when the overlay closes.

## Performance
PrtSc to a fully painted overlay takes about 17–28 ms. Most of that is waiting for the next display refresh to get a fresh frame.
- **Prepared at startup:** the GPU device, GDI+, the fonts and the overlay window. The window is reused and hidden between captures.
- **Off the critical path:** GPU object release and back-buffer allocation run only after the overlay is visible.
- **Dimming:** the screenshot is dimmed once, so painting is plain image copies, including while you drag.
- **Smooth display:** the first frame is painted while the window is hidden from the compositor (cloaked), so you never see a partial frame. Later frames are composed off-screen.
- **Taskbar:** the overlay is marked `NonRudeHWND`, so the taskbar doesn't drop and pop back on a quick Esc.

## Windows settings it changes
- `HKCU\Control Panel\Keyboard\PrintScreenKeyForSnippingEnabled = 0`. Windows 11 swallows PrtSc otherwise. Revert under Settings > Accessibility > Keyboard.
- Autostart: `HKCU\Software\Microsoft\Windows\CurrentVersion\Run\Screenshotter`. Remove with `reg delete HKCU\Software\Microsoft\Windows\CurrentVersion\Run /v Screenshotter /f`

## Security
- Input whitelist: the overlay reacts only to the shortcuts listed above, with exactly those modifiers. Alt combos (including Alt+F4), F10, the Alt+Space system menu, character and IME input, and system commands are ignored. Mouse, touch and pen work normally.
- DLLs load only from System32 (`SetDefaultDllDirectories`, `/DEPENDENTLOADFLAG:0x800`).
- No DLL injection through global window hooks, AppInit_DLLs or Winsock LSPs (extension-point mitigation policy), so overlays like RivaTuner's don't load into Screenshotter. Injection by a program that writes into the process directly (same user) can't be blocked.
- Built with Control Flow Guard and CET shadow-stack compatibility.
- Runs without admin rights and opens no network connections.
- Screenshots exist only in memory and on the clipboard, unless you save one with Ctrl+S.
